#include "sidebar.h"
#include <ApplicationServices/ApplicationServices.h>
#include <dispatch/dispatch.h>
#include <libproc.h>
#include <limits.h>
#include <sqlite3.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

enum { OFF, CONNECTING, ACTIVE, DENIED, UNAVAILABLE };
static atomic_int status;
static atomic_uint generation;
static bool watching;

bool sidebar_permitted(void) {
    return AXIsProcessTrusted();
}

// Only on explicit request from Settings. The process that listens for
// clicks must ask macOS for access, even when started as a login item.
void sidebar_request_access(void) {
    const void *keys[]={kAXTrustedCheckOptionPrompt};
    const void *values[]={kCFBooleanTrue};
    CFDictionaryRef options=CFDictionaryCreate(NULL,keys,values,1,
        &kCFTypeDictionaryKeyCallBacks,&kCFTypeDictionaryValueCallBacks);
    if (!options) return;
    AXIsProcessTrustedWithOptions(options);
    CFRelease(options);
}

const char *sidebar_status(void) {
    static const char *const names[]={"off","connecting","active","denied","unavailable"};
    return names[atomic_load(&status)];
}

bool sidebar_resolve(const char *db,const char *name,char id[ID_LEN+1]) {
    if (!name || !*name) return false;
    sqlite3 *conn=NULL;
    sqlite3_stmt *stmt=NULL;
    bool found=false;
    if (sqlite3_open_v2(db,&conn,SQLITE_OPEN_READONLY|SQLITE_OPEN_NOMUTEX,NULL)!=SQLITE_OK)
        goto finish;
    sqlite3_busy_timeout(conn,75);
    bool names=sqlite3_table_column_metadata(conn,NULL,"threads","name",NULL,NULL,NULL,NULL,NULL)==SQLITE_OK;
    bool archive=sqlite3_table_column_metadata(conn,NULL,"threads","archived",NULL,NULL,NULL,NULL,NULL)==SQLITE_OK;
    char sql[192];
    snprintf(sql,sizeof sql,"SELECT id FROM threads WHERE %strim(%s)=?1 LIMIT 2",
             archive?"archived=0 AND ":"",names?"coalesce(nullif(trim(name),''),title)":"title");
    if (sqlite3_prepare_v2(conn,sql,-1,&stmt,NULL)!=SQLITE_OK) goto finish;
    sqlite3_bind_text(stmt,1,name,-1,SQLITE_STATIC);
    if (sqlite3_step(stmt)==SQLITE_ROW) {
        const char *candidate=(const char *)sqlite3_column_text(stmt,0);
        if (candidate && valid_id(candidate)) {
            strcpy(id,candidate);
            found=sqlite3_step(stmt)==SQLITE_DONE;
        }
    }
finish:
    sqlite3_finalize(stmt);
    if (conn) sqlite3_close(conn);
    return found;
}

// Both the standalone client and the ChatGPT build exposing Codex share this ID.
static pid_t desktop_pid(void) {
    pid_t pids[4096];
    int bytes=proc_listpids(PROC_ALL_PIDS,0,pids,sizeof pids);
    for (int i=0;i<bytes/(int)sizeof(pid_t);i++) {
        char name[64],path[PROC_PIDPATHINFO_MAXSIZE];
        if (pids[i]<=0 || !proc_name(pids[i],name,sizeof name) ||
            (strcmp(name,"ChatGPT") && strcmp(name,"Codex"))) continue;
        if (proc_pidpath(pids[i],path,sizeof path)<=0) continue;
        char *end=strstr(path,".app/Contents/MacOS/");
        if (!end) continue;
        CFURLRef url=CFURLCreateFromFileSystemRepresentation(NULL,(const UInt8 *)path,
                                                             end-path+4,true);
        if (!url) continue;
        CFDictionaryRef info=CFBundleCopyInfoDictionaryForURL(url);
        CFRelease(url);
        if (!info) continue;
        CFTypeRef id=CFDictionaryGetValue(info,kCFBundleIdentifierKey);
        bool match=id && CFEqual(id,CFSTR("com.openai.codex"));
        CFRelease(info);
        if (match) return pids[i];
    }
    return 0;
}

static CFTypeRef attribute(AXUIElementRef node,CFStringRef key) CF_RETURNS_RETAINED;
static CFTypeRef attribute(AXUIElementRef node,CFStringRef key) {
    CFTypeRef value=NULL;
    AXUIElementCopyAttributeValue(node,key,&value);
    return value;
}

static bool row_classes(CFTypeRef list) {
    if (!list || CFGetTypeID(list)!=CFArrayGetTypeID()) return false;
    bool row=false, thread=false;
    for (CFIndex i=0;i<CFArrayGetCount(list);i++) {
        CFStringRef value=CFArrayGetValueAtIndex(list,i);
        if (CFGetTypeID(value)!=CFStringGetTypeID()) continue;
        if (CFEqual(value,CFSTR("sidebar-item"))) row=true;
        if (CFStringFind(value,CFSTR("sidebar-thread-selected"),0).location!=kCFNotFound)
            thread=true;
    }
    return row && thread;
}

// Only accept the thread's own button under the sidebar. A nested action,
// folder, tab, menu, or matching text in a conversation must not acknowledge it.
static bool thread_at(AXUIElementRef app,CGPoint point,char *title,size_t capacity) {
    AXUIElementRef node=NULL;
    if (AXUIElementCopyElementAtPosition(app,point.x,point.y,&node)!=kAXErrorSuccess || !node)
        return false;
    bool row=false,sidebar=false;
    for (int depth=0;node && depth<36;depth++) {
        bool stop=false;
        if (row) {
            CFTypeRef id=attribute(node,CFSTR("AXDOMIdentifier"));
            sidebar=id && CFEqual(id,CFSTR("app-shell-sidebar"));
            if (id) CFRelease(id);
            stop=sidebar;
        } else {
            CFTypeRef role=attribute(node,kAXRoleAttribute);
            if (role && CFEqual(role,kAXButtonRole)) {
                CFTypeRef classes=attribute(node,CFSTR("AXDOMClassList"));
                if (row_classes(classes)) {
                    CFTypeRef label=attribute(node,kAXTitleAttribute);
                    row=label && CFGetTypeID(label)==CFStringGetTypeID() &&
                        CFStringGetCString(label,title,capacity,kCFStringEncodingUTF8) && *title;
                    if (label) CFRelease(label);
                }
                if (classes) CFRelease(classes);
                stop=!row;
            } else if (role && !(CFEqual(role,kAXGroupRole) || CFEqual(role,kAXStaticTextRole)
                                 || CFEqual(role,kAXImageRole))) stop=true;
            if (role) CFRelease(role);
        }
        AXUIElementRef parent=stop?NULL:(AXUIElementRef)attribute(node,kAXParentAttribute);
        CFRelease(node);
        node=parent;
    }
    if (node) CFRelease(node);
    return row && sidebar;
}

struct monitor {
    AXUIElementRef app;
    CFMachPortRef tap;
    const char *db;
    int fd;
    unsigned token;
    bool down;
    CGPoint origin;
    char id[ID_LEN+1];
};

static CGEventRef click(CGEventTapProxy proxy,CGEventType type,CGEventRef e,void *context) {
    (void)proxy;
    struct monitor *m=context;
    if (m->token!=atomic_load(&generation)) return e;
    if (type==kCGEventTapDisabledByTimeout || type==kCGEventTapDisabledByUserInput) {
        m->down=false;
        if (type==kCGEventTapDisabledByTimeout) CGEventTapEnable(m->tap,true);
        return e;
    }
    CGPoint point=CGEventGetLocation(e);
    if (type==kCGEventLeftMouseDown) {
        // Identify the row before navigation can reorder the sidebar.
        char name[4096];
        m->down=!(CGEventGetFlags(e)&(kCGEventFlagMaskControl|kCGEventFlagMaskCommand))
            && thread_at(m->app,point,name,sizeof name) && sidebar_resolve(m->db,name,m->id);
        m->origin=point;
    } else if (type==kCGEventLeftMouseUp && m->down) {
        m->down=false;
        double dx=point.x-m->origin.x,dy=point.y-m->origin.y;
        if (dx*dx+dy*dy>25) return e;
        if (m->token==atomic_load(&generation)) {
            char line[ID_LEN+16];
            int size=snprintf(line,sizeof line,"clicked %s\n",m->id);
            (void)write(m->fd,line,(size_t)size);
        }
    }
    return e;
}

static void monitor_clicks(unsigned token,const char *db,int fd) {
    while (atomic_load(&generation)==token) {
        bool allowed=sidebar_permitted();
        pid_t pid=allowed?desktop_pid():0;
        struct monitor m={.db=db,.fd=fd,.token=token};
        if (pid) m.tap=CGEventTapCreateForPid(pid,kCGTailAppendEventTap,kCGEventTapOptionListenOnly,
            CGEventMaskBit(kCGEventLeftMouseDown)|CGEventMaskBit(kCGEventLeftMouseUp),click,&m);
        if (!m.tap) {
            if (atomic_load(&generation)==token) atomic_store(&status,allowed?UNAVAILABLE:DENIED);
            sleep(2);
            continue;
        }
        m.app=AXUIElementCreateApplication(pid);
        AXUIElementSetMessagingTimeout(m.app,0.15);
        CFRunLoopSourceRef source=CFMachPortCreateRunLoopSource(NULL,m.tap,0);
        CFRunLoopAddSource(CFRunLoopGetCurrent(),source,kCFRunLoopDefaultMode);
        if (atomic_load(&generation)==token) atomic_store(&status,ACTIVE);
        while (atomic_load(&generation)==token && CFMachPortIsValid(m.tap) && !kill(pid,0) && sidebar_permitted())
            CFRunLoopRunInMode(kCFRunLoopDefaultMode,2,true);
        CFRunLoopRemoveSource(CFRunLoopGetCurrent(),source,kCFRunLoopDefaultMode);
        CFMachPortInvalidate(m.tap);
        CFRelease(source);
        CFRelease(m.tap);
        CFRelease(m.app);
    }
}

void sidebar_watch(bool enabled,const char *db,int events) {
    if (enabled==watching) return;
    watching=enabled;
    unsigned token=atomic_fetch_add(&generation,1)+1;
    atomic_store(&status,enabled?CONNECTING:OFF);
    if (!enabled) return;
    // A just-cancelled run loop may still be sleeping. Don't delay a new reminder.
    dispatch_queue_t queue=dispatch_get_global_queue(QOS_CLASS_UTILITY,0);
    dispatch_async(queue,^{ monitor_clicks(token,db,events); });
}
