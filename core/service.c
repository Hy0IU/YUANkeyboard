#include "state.h"
#include "device.h"
#include "power.h"
#include "codex.h"
#include "sidebar.h"
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <mach-o/dyld.h>
#include <signal.h>
#include <spawn.h>
#include <sqlite3.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/event.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#define LEN(a) (sizeof(a)/sizeof(*(a)))
#define CMD 768
enum { OPENCODE_LEASE_MS=30000 };
static Model model;
static bool simulated, source_ok, source_open, stopping, sleeping, power_monitor;
static unsigned seen_power;
static int64_t source_retry=INT64_MAX;
static int source_delay=1000;
static char base[PATH_MAX], sessions[PATH_MAX], db[PATH_MAX];
static struct sockaddr_un addr={.sun_family=AF_UNIX};
static int events[2], queue, listener, watch[2]={-1,-1};
static Output last;
static bool reset_output;
static int64_t read_at=INT64_MAX, reconnect_at=INT64_MAX;
static int reconnect_delay=1000;
static int64_t opencode_seen;
static const char *truth(bool b) {return b ? "true":"false";}
static int64_t millis(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC,&ts);
    return ts.tv_sec*1000LL + ts.tv_nsec/1000000;
}

static bool paths(void) {
    const char *home=getenv("HOME"), *custom=getenv("YK_HOME");
    const char *codex=getenv("CODEX_HOME");
    if (!home || home[0]!='/') return false;
    if (custom && *custom) {
        if (custom[0]!='/' || strlcpy(base,custom,sizeof(base))>=sizeof(base)) return false;
    } else if (snprintf(base,sizeof(base),"%s/Library/Application Support/YUANkeyboard",home)>=PATH_MAX) return false;
    if (!codex || !*codex) {
        static char fallback[PATH_MAX];
        if (snprintf(fallback,sizeof(fallback),"%s/.codex",home)>=PATH_MAX) return false;
        codex=fallback;
    }
    if (snprintf(sessions,sizeof(sessions),"%s/sessions",codex)>=PATH_MAX ||
        snprintf(db,sizeof(db),"%s/state_5.sqlite",codex)>=PATH_MAX) return false;
    if (snprintf(addr.sun_path,sizeof(addr.sun_path),"%s/yk.sock",base)>=(int)sizeof(addr.sun_path)) return false;
    addr.sun_len=SUN_LEN(&addr);
    return true;
}

static void load_settings(void) {
    model_init(&model);
    FILE *f=fopen("lights.conf","r");
    if (f) {
        char data[CMD];
        size_t n=fread(data,1,sizeof(data)-1,f);
        data[n]=0;
        if (feof(f)) parse_lights(data,model.lights,4);
        fclose(f);
    }
}
static bool save_settings(const char *args) {
    Light proposed[4];
    if (!parse_lights(args,proposed,4)) return false;
    char tmp[]="lights.XXXXXX";
    int fd=mkstemp(tmp);
    if (fd<0) return false;
    bool ok=dprintf(fd,"%s\n",args)>0 && !fsync(fd);
    if (close(fd) || !ok || rename(tmp,"lights.conf")) {unlink(tmp); return false;}
    memcpy(model.lights,proposed,sizeof(proposed));
    model.demo=IDLE;
    return true;
}

static void load_agent_settings(void) {
    FILE *f=fopen("agents.conf","r");
    if (!f) return;
    unsigned muted;
    char extra;
    if (fscanf(f,"%u %c",&muted,&extra)==1 && muted<=(CODEX_SOURCE|OPENCODE_SOURCE))
        model.muted_sources=muted;
    fclose(f);
}

static bool set_agent(const char *args) {
    unsigned source;
    if (!strncmp(args,"codex ",6)) {source=CODEX_SOURCE;args+=6;}
    else if (!strncmp(args,"opencode ",9)) {source=OPENCODE_SOURCE;args+=9;}
    else return false;

    unsigned muted=model.muted_sources;
    if (!strcmp(args,"on")) muted &= ~source;
    else if (!strcmp(args,"off")) muted |= source;
    else return false;
    if (muted==model.muted_sources) return true;

    char tmp[]="agents.XXXXXX";
    int fd=mkstemp(tmp);
    if (fd<0) return false;
    bool ok=dprintf(fd,"%u\n",muted)>0 && !fsync(fd);
    if (close(fd) || !ok || rename(tmp,"agents.conf")) {unlink(tmp);return false;}
    model.muted_sources=muted;
    if (model_active(&model)==PINNED) model.demo=IDLE;
    return true;
}

// Only session/turn IDs and priority flags are persisted, never titles or content.
static bool save_priorities(void) {
    char tmp[]="priority.XXXXXX";
    int fd=mkstemp(tmp);
    if (fd<0) return false;
    bool ok=true;
    for (size_t i=0;i<model.count && ok;i++) {
        const Session *s=model.sessions+i;
        if (s->priority==HELD) ok=dprintf(fd,"%c %s\n",s->held_cli?'C':'H',s->id)>0;
        if (s->priority==ARMED) ok=dprintf(fd,"A %s %s\n",s->id,s->turn)>0;
    }
    if (ok) ok=!fsync(fd);
    if (close(fd) || !ok || rename(tmp,"priority.conf")) {unlink(tmp);return false;}
    return true;
}

static enum Priority priority_for(const char *id) {
    for (size_t i=0;i<model.count;i++)
        if (!strcmp(model.sessions[i].id,id)) return model.sessions[i].priority;
    return NORMAL;
}

static void load_priorities(void) {
    FILE *f=fopen("priority.conf","r");
    if (!f) return;
    char data[2*ID_LEN+6];
    while (model.count<MAX_SESSIONS && fgets(data,sizeof data,f)) {
        data[strcspn(data,"\n")]=0;
        if (strlen(data)<3) continue;
        char *turn=data+2;
        const char *id=strsep(&turn," ");
        if (turn && *turn && !valid_id(turn)) continue;
        if ((data[0]!='H' && data[0]!='C' && data[0]!='A') || data[1]!=' ' || !valid_id(id) ||
            priority_for(id)!=NORMAL) continue;
        Session *s=model.sessions+model.count++;
        *s=(Session){.priority=data[0]=='A'?ARMED:HELD,.held_cli=data[0]=='C',.cli=data[0]=='C'};
        strcpy(s->id,id);
        if (turn) strcpy(s->turn,turn);
    }
    fclose(f);
}

static bool restore_completion(const char *id,const char *turn) {
    if (!*turn) return false;
    for (size_t i=0;i<model.count;i++) {
        const Session *s=model.sessions+i;
        if (s->priority==ARMED && !strcmp(s->id,id) && !strcmp(s->turn,turn)) return true;
    }
    return false;
}

static bool priority_change(const char *id,enum Priority from,enum Priority to) {
    Model before=model;
    if (!model_priority(&model,id,from,to)) return false;
    if (save_priorities()) return true;
    model=before;
    return false;
}

static bool desktop_priority(enum Priority priority) {
    for (size_t i=0;i<model.count;i++) {
        const Session *s=model.sessions+i;
        if (s->priority==priority && !(priority==HELD?s->held_cli:s->cli)) return true;
    }
    return false;
}

static bool release_held(const char *id,bool cli) {
    for (size_t i=0;i<model.count;i++) {
        const Session *s=model.sessions+i;
        if (s->priority==HELD && s->held_cli==cli && !strcmp(s->id,id))
            return priority_change(id,HELD,NORMAL);
    }
    return false;
}

static bool subscribe(int fd,int16_t filter,uint32_t flags) {
    struct kevent change;
    EV_SET(&change,fd,filter,EV_ADD|EV_CLEAR,flags,0,NULL);
    return kevent(queue,&change,1,NULL,0,NULL)==0;
}
static bool needs_receipt(const Session *s) {
    return session_source(s->id)==CODEX_SOURCE &&
        s->turn[0] && (s->state==UNREAD || s->state==EXTENDED || s->state==ERROR_UNREAD);
}
// Only inspect receipts for known completed turns. Never infer a read from focus.
static void check_receipts(void) {
    sqlite3 *connection=NULL;
    sqlite3_stmt *statement=NULL;
    if (sqlite3_open_v2(db,&connection,SQLITE_OPEN_READONLY|SQLITE_OPEN_NOMUTEX,NULL)!=SQLITE_OK) goto out;
    sqlite3_exec(connection,"PRAGMA cache_size=-64",NULL,NULL,NULL);
    if (sqlite3_prepare_v2(connection,
        "SELECT 1 FROM thread_read_receipts WHERE thread_id=?1 AND last_published_turn=?2 AND first_unread_turn IS NULL",
        -1,&statement,NULL)!=SQLITE_OK) goto out;
    for (size_t i=model.count;i--;) {
        Session s=model.sessions[i];
        if (!needs_receipt(&s)) continue;
        sqlite3_bind_text(statement,1,s.id,-1,SQLITE_TRANSIENT);
        sqlite3_bind_text(statement,2,s.turn,-1,SQLITE_TRANSIENT);
        int r=sqlite3_step(statement);
        sqlite3_reset(statement);
        if (r==SQLITE_ROW) model_ack(&model,s.id);
        else if (r==SQLITE_BUSY || r==SQLITE_LOCKED) read_at=millis()+1000;
    }
out:
    sqlite3_finalize(statement);
    if (connection) sqlite3_close(connection);
}
static void receipts(int64_t now) {
    bool pending=false;
    for (size_t i=0;i<model.count;i++) {
        const Session *s=&model.sessions[i];
        if (needs_receipt(s)) pending=true;
    }
    for (int i=0;i<2;i++) {
        if (!pending && watch[i]>=0) {close(watch[i]);watch[i]=-1;}
        if (pending && watch[i]<0) {
            char name[PATH_MAX+8];
            snprintf(name,sizeof(name),"%s%s",db,i?"-wal":"");
            int fd=open(name,O_EVTONLY|O_CLOEXEC);
            if (fd>=0) {
                if (subscribe(fd,EVFILT_VNODE,NOTE_WRITE|NOTE_RENAME|NOTE_DELETE)) {
                    watch[i]=fd;read_at=now;
                } else close(fd);
            }
        }
    }
    if (!pending) read_at=INT64_MAX;
    if (now>=read_at) {
        read_at=INT64_MAX;
        check_receipts();
    }
}
static const char *device(void) {
    if (sleeping) return "sleeping";
    return simulated?"ready":device_status();
}
static void refresh_device(void) {
    reconnect_at=INT64_MAX;
    reset_output=true;
    device_refresh();
}

static void schedule_reconnect(void) {
    // Back off only after an actual device error. Disconnected devices use
    // hotplug events, and healthy devices have no polling timer.
    reconnect_at=millis()+reconnect_delay;
    reconnect_delay=reconnect_delay<15000 ? 2*reconnect_delay : 30000;
    reset_output=true;
}

static bool render(int64_t now) {
    if (sleeping || reconnect_at!=INT64_MAX) return false;
    // If the Codex volume is late on wake, avoid flashing a stale running
    // state before reconciliation. A held completion stays authoritative.
    if (!(model.muted_sources & CODEX_SOURCE) && source_open && !source_ok &&
        model_active(&model)!=PINNED) return false;
    if (!strcmp(device(),"error")) {
        schedule_reconnect();
        return false;
    }
    Output o=model_output(&model,now);
    if (!reset_output && o.active==last.active && o.solid==last.solid && o.hue==last.hue &&
        o.sat==last.sat && o.brightness==last.brightness && o.speed==last.speed) return true;

    bool ok=simulated || (o.active ? device_apply(o.hue,o.sat,o.brightness,o.speed,o.solid)
                                   : device_restore());
    if (!ok && !strcmp(device(),"error")) {
        schedule_reconnect();
        return false;
    }
    // No retry timer for disabled lighting or a missing/ambiguous keyboard.
    // A hotplug or a new output invalidates this suppression.
    reset_output=false;
    reconnect_delay=1000;
    last=o;
    return ok;
}
static int64_t advance(void) {
    if (sleeping) return INT64_MAX;
    if (millis()>=reconnect_at) refresh_device();
    int64_t now=millis();
    int64_t opencode_deadline=INT64_MAX;
    bool expired_arm=false;
    for (size_t i=model.count;i--;) {
        const Session *s=model.sessions+i;
        if (session_source(s->id)!=OPENCODE_SOURCE ||
            (s->state!=RUNNING && s->state!=WAITING)) continue;
        int64_t expires=s->since+OPENCODE_LEASE_MS;
        if (now<expires) {
            if (expires<opencode_deadline) opencode_deadline=expires;
            continue;
        }
        char id[ID_LEN+1];
        strcpy(id,s->id);
        expired_arm |= s->priority==ARMED;
        model_event_from(&model,id,"cancel",NULL,now,true);
    }
    if (expired_arm) save_priorities();
    for (size_t i=0;i<model.count;i++) {
        const Session *s=model.sessions+i;
        if (!s->turn[0] || session_source(s->id)!=CODEX_SOURCE ||
            (s->state!=DONE && s->state!=ERROR_NEW)) continue;
        int seconds=model.lights[s->state==DONE ? 2 : 3].seconds;
        if (now>=s->since+1000*seconds) read_at=now;
    }
    int64_t deadline=model_tick(&model,now);
    receipts(now);
    if (!simulated) sidebar_watch(desktop_priority(HELD),db,events[1]);
    render(now);
    if (reconnect_at<deadline) deadline=reconnect_at;
    if (opencode_deadline<deadline) deadline=opencode_deadline;
    return deadline<read_at?deadline:read_at;
}
static void status(FILE *f,bool check_sidebar) {
    fprintf(f,"{\"pid\":%d,\"device\":\"%s\",\"paused\":%s,\"active\":\"%s\",\"source\":%s,"
        "\"preview\":%s,\"lights\":{",getpid(),device(),truth(model.paused),states[model_active(&model)],
        truth(source_ok),truth(model.demo!=IDLE));
    for (int i=0;i<4;i++) {
        Light l=model.lights[i];
        fprintf(f,"%s\"%s\":{\"hue\":%d,\"sat\":%d,\"brightness\":%d,\"speed\":%d,\"seconds\":%d,\"dim\":%d",
            i?",":"",states[keys[i]],l.hue,l.sat,l.brightness,l.speed,l.seconds,l.dim);
        if (keys[i]==DONE) fprintf(f,",\"idleSeconds\":%d",l.idle_seconds);
        fputc('}',f);
    }
    fprintf(f,"},\"sleeping\":%s,\"powerMonitoring\":%s,",truth(sleeping),truth(power_monitor));
    fprintf(f,"\"deviceIssue\":\"%s\",\"openCodeConnected\":%s,",simulated?"":device_issue(),
        truth(opencode_seen && !sleeping && millis()-opencode_seen<OPENCODE_LEASE_MS));
    fprintf(f,"\"agentLights\":{\"codex\":%s,\"opencode\":%s},",
        truth(!(model.muted_sources & CODEX_SOURCE)),truth(!(model.muted_sources & OPENCODE_SOURCE)));
    const char *sidebar=sidebar_status();
    if (!sleeping && !simulated && !desktop_priority(HELD) &&
        (check_sidebar || desktop_priority(ARMED)) && !sidebar_permitted()) sidebar="denied";
    fprintf(f,"\"sidebar\":\"%s\",\"sessions\":[",sidebar);
    for (size_t i=0;i<model.count;i++) {
        Session *s=model.sessions+i;
        fprintf(f,"%s{\"id\":\"%s\",\"state\":\"%s\"",i?",":"",s->id,states[s->state]);
        if (session_source(s->id)==OPENCODE_SOURCE)
            fputs(",\"client\":\"opencode\"",f);
        else if (s->priority==HELD?s->held_cli:s->cli) fputs(",\"client\":\"cli\"",f);
        if (s->priority!=NORMAL) fprintf(f,",\"priority\":\"%s\"",s->priority==HELD?"held":"armed");
        fputc('}',f);
    }
    fputs("]}\n",f);
}

static void suspend_service(void);
static void wake_service(void);

static bool receive_event(const char *id,const char *state,const char *turn,int64_t when,bool cli) {
    enum Priority before=priority_for(id);
    if (!model_event_from(&model,id,state,turn,when,cli)) return false;
    return priority_for(id)==before || save_priorities();
}

static void replay(const char *id,const char *state,const char *turn,bool cli,unsigned age) {
    receive_event(id,state,turn,millis()-age,cli);
}

static bool opencode_event(char *args) {
    char *session=strsep(&args," ");
    if (!args || strncmp(session,"ses_",4) || !valid_id(session) ||
        strlen(session)>ID_LEN-(sizeof OPENCODE_PREFIX-1)) return false;
    char id[ID_LEN+1];
    snprintf(id,sizeof id,OPENCODE_PREFIX "%s",session);
    char *state=strsep(&args," ");
    if (args && !valid_id(args)) return false;
    bool active=!strcmp(state,"running") || !strcmp(state,"waiting");
    if (!active && strcmp(state,"done") && strcmp(state,"error") && strcmp(state,"cancel"))
        return false;
    int64_t now=millis();
    opencode_seen=now;
    if (!active) {
        // Multiple TUIs can see the same event. Accept a verdict only for a live turn.
        for (size_t i=0;i<model.count;i++) {
            const Session *s=model.sessions+i;
            if (!strcmp(s->id,id) && (s->state==RUNNING || s->state==WAITING) &&
                (!args || !s->turn[0] || !strcmp(s->turn,args)))
                return receive_event(id,state,args,now,true);
        }
        return true;
    }
    return receive_event(id,state,args,now,true);
}

static bool command(char *line,bool cli) {
    if (simulated && !strcmp(line,"mock-sleep")) {suspend_service();return true;}
    if (simulated && !strcmp(line,"mock-wake")) {wake_service();return true;}
    if (sleeping && strcmp(line,"stop")) return false;
    char *cursor=line,*op=strsep(&cursor," ");
    if (!strcmp(op,"agent-lights") && cursor) return set_agent(cursor);
    if (!strcmp(op,"opencode-heartbeat") && !cursor) {
        opencode_seen=millis();
        return true;
    }
    if (!strcmp(op,"opencode-event") && cursor) return opencode_event(cursor);
    if (!strcmp(op,"event") && cursor) {
        const char *id=strsep(&cursor," ");
        const char *state=strsep(&cursor," ");
        if (!state) return false;
        return receive_event(id,state,cursor,millis(),cli);
    }
    if (!strcmp(op,"confirm-cli") && cursor) return release_held(cursor,true);
    if (!strcmp(op,"confirm-desktop") && cursor) return release_held(cursor,false);
    if (!strcmp(op,"request-sidebar-access") && !cursor && !simulated) {
        sidebar_request_access();
        return true;
    }
    if (!strcmp(op,"arm") && cursor) return priority_change(cursor,NORMAL,ARMED);
    if (!strcmp(op,"disarm") && cursor) return priority_change(cursor,ARMED,NORMAL);
    if (simulated && !strcmp(op,"mock-click") && cursor) {
        char id[ID_LEN+1];
        return sidebar_resolve(db,cursor,id) && release_held(id,false);
    }
    if (!strcmp(op,"ack") && cursor) return model_ack(&model,cursor);
    if (!strcmp(op,"save") && cursor) return save_settings(cursor);
    bool update=!strcmp(op,"updatepreview");
    if ((update || !strcmp(op,"preview")) && cursor) {
        const char *name=strsep(&cursor," ");
        if (!cursor) return false;
        for (int i=0;i<4;i++) {
            if (strcmp(name,states[keys[i]])) continue;
            Light l;
            if (!parse_lights(cursor,&l,1)) return false;
            int64_t now=millis();
            if (!model_preview(&model,keys[i],l,update,now)) return false;
            if (!update) reset_output=true;
            if (!render(now)) {model.demo=IDLE;reset_output=true;return false;}
            return true;
        }
        return false;
    }
    if (cursor) return false;
    if (!strcmp(op,"cancelpreview")) model.demo=IDLE;
    else if (!strcmp(op,"stop")) stopping=true;
    else if (!strcmp(op,"pause") || !strcmp(op,"resume")) {
        model.paused=!strcmp(op,"pause");
        if (!model.paused && reconnect_at!=INT64_MAX) reconnect_at=0;
        model.demo=IDLE;
        reset_output=true;
    } else return false;
    return true;
}

static void timeout_socket(int fd,int ms) {
    struct timeval tv={ms/1000,(ms%1000)*1000};
    setsockopt(fd,SOL_SOCKET,SO_RCVTIMEO,&tv,sizeof(tv));
    setsockopt(fd,SOL_SOCKET,SO_SNDTIMEO,&tv,sizeof(tv));
}
static void respond(int fd) {
    uid_t uid;gid_t gid;
    if (getpeereid(fd,&uid,&gid) || uid!=getuid()) {close(fd);return;}
    timeout_socket(fd,250);
    char text[CMD];
    size_t used=0;
    while (used<sizeof(text)-1) {
        ssize_t n=read(fd,text+used,sizeof(text)-1-used);
        if (n<=0) break;
        used+=n;
        if (memchr(text,'\n',used)) break;
    }
    FILE *f=fdopen(fd,"w");
    if (!f) {close(fd);return;}
    if (!used || text[used-1]!='\n' || memchr(text,0,used) || memchr(text,'\n',used-1)) {
        fputs("ERR\n",f);
    } else {
        text[used-1]=0;
        if (!strcmp(text,"status") || !strcmp(text,"status-sidebar"))
            status(f,!strcmp(text,"status-sidebar"));
        else {
            bool ok=command(text,false);
            if (!stopping) advance();
            else if (!simulated && !sleeping) ok=device_restore();
            fputs(ok?"OK\n":"ERR\n",f);
        }
    }
    fclose(f);
}
static void incoming(bool allow_hotplug) {
    static char partial[CMD];static size_t used;
    char data[4096];
    ssize_t n;
    while ((n=read(events[0],data,sizeof(data)))>0) {
        for (ssize_t i=0;i<n;i++) {
            if (data[i]!='\n') {
                if (used<sizeof(partial)-1) partial[used++]=data[i];
                continue;
            }
            partial[used]=0;used=0;
            if (!strcmp(partial,"device") && !simulated && allow_hotplug && !sleeping) {
                reconnect_delay=1000;
                refresh_device();
            }
            else if (!strncmp(partial,"event ",6)) command(partial,false);
            else if (!strncmp(partial,"cli-event ",10)) command(partial+4,true);
            else if (!strncmp(partial,"clicked ",8)) release_held(partial+8,false);
        }
    }
}
static void sync_source(void) {
    if (source_open) {
        source_ok=codex_resume(replay);
    } else {
        source_ok=source_open=codex_start(sessions,events[1],restore_completion);
        if (source_ok) {
            incoming(true);
            // Never carry an unconfirmed, stale arm into a future turn.
            for (size_t i=model.count;i--;) {
                const Session *s=model.sessions+i;
                if (s->priority==ARMED && s->state==IDLE) priority_change(s->id,ARMED,NORMAL);
            }
        }
    }
    if (source_ok) {
        source_retry=INT64_MAX;
        source_delay=1000;
    } else {
        source_retry=millis()+source_delay;
        source_delay=source_delay<30000?source_delay*2:60000;
    }
}

static void suspend_service(void) {
    if (sleeping) return;
    // Finish processing records already queued before freezing the model.
    if (source_ok) codex_suspend();
    incoming(false);
    sleeping=true;
    source_ok=false;
    model.demo=IDLE;
    reconnect_at=read_at=source_retry=INT64_MAX;
    for (size_t i=0;i<LEN(watch);i++) {
        if (watch[i]>=0) close(watch[i]);
        watch[i]=-1;
    }
    if (!simulated) {
        sidebar_watch(false,db,events[1]);
        device_sleep();
    }
}

static void wake_service(void) {
    if (!sleeping) return;
    sleeping=false;
    reconnect_delay=source_delay=1000;
    reset_output=true;
    if (!getenv("YK_NO_SOURCE")) sync_source();
    read_at=0; // Check receipts before choosing the first visible state.
    if (!simulated) refresh_device();
}

static void sync_power(void) {
    unsigned generation=power_generation();
    if (generation==seen_power) return;
    seen_power=generation;
    // Even if both notifications coalesced, never reuse a pre-sleep handle.
    suspend_service();
    if (generation&1) power_prepared(generation);
    else wake_service();
}

static int serve(void) {
    umask(077);
    struct stat st;
    if ((mkdir(base,0700) && errno!=EEXIST) || lstat(base,&st) || !S_ISDIR(st.st_mode) ||
        st.st_uid!=getuid() || (st.st_mode&077) || chdir(base)) return 1;
    int lock=open("lock",O_CREAT|O_RDWR|O_NOFOLLOW,0600);
    if (lock<0 || flock(lock,LOCK_EX|LOCK_NB)) return 1;
    load_settings();
    load_agent_settings();
    load_priorities();
    queue=kqueue();
    listener=socket(AF_UNIX,SOCK_STREAM,0);
    if (queue<0 || listener<0 || pipe(events)) return 1;
    unlink(addr.sun_path);
    if (bind(listener,(void *)&addr,sizeof(addr)) || listen(listener,16)) return 1;
    if (fcntl(events[0],F_SETFL,O_NONBLOCK) || fcntl(events[1],F_SETFL,O_NONBLOCK)) return 1;
    if (!subscribe(events[0],EVFILT_READ,0) || fcntl(listener,F_SETFL,O_NONBLOCK) ||
        !subscribe(listener,EVFILT_READ,0)) return 1;
    int sigs[]={SIGINT,SIGTERM,SIGHUP};
    for (size_t i=0;i<LEN(sigs);i++) {
        signal(sigs[i],SIG_IGN);
        if (!subscribe(sigs[i],EVFILT_SIGNAL,0)) return 1;
    }
    const char *mock=getenv("YK_MOCK");
    simulated=mock && !strcmp(mock,"1");
    int64_t power_retry=INT64_MAX;
    if (!simulated) {
        power_monitor=power_start(queue);
        if (!power_monitor) power_retry=millis()+30000;
        device_set_recovery_dir(base);
        if (!device_start(events[1])) return 1;
        refresh_device();
    }
    if (!getenv("YK_NO_SOURCE")) source_retry=0;
    while (!stopping) {
        if (!power_monitor && millis()>=power_retry) {
            power_monitor=power_start(queue);
            power_retry=power_monitor?INT64_MAX:millis()+30000;
        }
        if (power_monitor) sync_power();
        if (!sleeping && millis()>=source_retry) sync_source();
        int64_t deadline=advance();
        if (source_retry<deadline) deadline=source_retry;
        if (power_retry<deadline) deadline=power_retry;
        int64_t wait=deadline-millis();
        if (wait<0) wait=0;
        struct timespec timeout={wait/1000,wait%1000*1000000};
        struct kevent list[12];
        int n=kevent(queue,NULL,0,list,LEN(list),deadline==INT64_MAX?NULL:&timeout);
        if (n<0 && errno!=EINTR) break;
        // Handle power before USB, IPC or file notifications in the same batch.
        if (power_monitor) sync_power();
        for (int i=0;i<n && !stopping;i++) {
            if (list[i].filter==EVFILT_USER) continue;
            int fd=(int)list[i].ident;
            if (list[i].filter==EVFILT_SIGNAL) {stopping=true;break;}
            if (fd==listener) {
                int client;
                while (!stopping && (client=accept(listener,NULL,NULL))>=0) {
                    fcntl(client,F_SETFL,0);
                    respond(client);
                }
            } else if (fd==events[0]) incoming(true);
            else if (!sleeping && list[i].filter==EVFILT_VNODE) {
                if (read_at==INT64_MAX) read_at=millis()+300;
                if (list[i].fflags&(NOTE_DELETE|NOTE_RENAME)) {
                    for (int k=0;k<2;k++) if (watch[k]==fd) {close(fd);watch[k]=-1;}
                }
            }
        }
    }
    close(listener);
    unlink(addr.sun_path);
    if (!simulated) {sidebar_watch(false,db,events[1]);device_stop();}
    if (source_open) codex_stop();
    if (power_monitor) power_stop();
    return 0;
}

static int connect_service(void) {
    int fd=socket(AF_UNIX,SOCK_STREAM,0);
    if (fd<0) return -1;
    timeout_socket(fd,5000);
    uid_t uid;gid_t gid;
    if (connect(fd,(void *)&addr,sizeof(addr)) || getpeereid(fd,&uid,&gid) || uid!=getuid()) {
        close(fd);return -1;
    }
    return fd;
}

extern char **environ;
static int start_service(void) {
    int fd=connect_service();
    if (fd>=0) {close(fd);return 0;}
    char path[PATH_MAX]; uint32_t len=sizeof(path);
    if (_NSGetExecutablePath(path,&len)) return 1;
    posix_spawnattr_t attr;
    posix_spawn_file_actions_t actions;
    posix_spawnattr_init(&attr);
    posix_spawnattr_setflags(&attr,POSIX_SPAWN_SETSID|POSIX_SPAWN_CLOEXEC_DEFAULT);
    posix_spawn_file_actions_init(&actions);
    for (int i=0;i<=2;i++) posix_spawn_file_actions_addopen(&actions,i,"/dev/null",i?O_WRONLY:O_RDONLY,0);
    char *args[]={path,"serve",NULL};
    pid_t pid;
    int err=posix_spawn(&pid,path,&actions,&attr,args,environ);
    posix_spawn_file_actions_destroy(&actions);
    posix_spawnattr_destroy(&attr);
    if (err) return 1;
    for (int i=0;i<100;i++) {
        usleep(30000);
        fd=connect_service();
        if (fd>=0) {close(fd);return 0;}
        if (kill(pid,0)) break;
    }
    return 1;
}

int main(int argc,char **argv) {
    signal(SIGPIPE,SIG_IGN);
    if (!paths() || argc<2) return 1;
    if (!strcmp(argv[1],"serve")) return serve();
    if (!strcmp(argv[1],"start")) return start_service();
    if (strcmp(argv[1],"ctl") || argc<3) {
        fputs("yk-core start | serve | ctl status|pause|resume|stop|ack ID|event ID STATE\n",stderr);
        return 1;
    }
    char text[CMD]={0};
    for (int i=2;i<argc;i++) {
        if (i>2 && strlcat(text," ",sizeof(text))>=sizeof(text)) return 1;
        if (strlcat(text,argv[i],sizeof(text))>=sizeof(text)) return 1;
    }
    if (strchr(text,'\n')) return 1;
    int fd=connect_service();
    if (fd<0) return 2;
    if (dprintf(fd,"%s\n",text)<0) {close(fd);return 1;}
    FILE *in=fdopen(fd,"r");
    if (!in) {close(fd);return 1;}
    char result[32768];
    bool ok=fgets(result,sizeof(result),in) && strchr(result,'\n');
    fclose(in);
    if (!ok) return 1;
    fputs(result,stdout);
    return strcmp(result,"ERR\n")==0;
}
