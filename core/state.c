#include "state.h"
#include <stdlib.h>
#include <string.h>

const char *const states[]={"idle","unread","running","done","errorUnread","error","waiting"};
const enum State keys[]={RUNNING,WAITING,DONE,ERROR_NEW};

void model_init(Model *m) {
    *m=(Model){.lights={{148,153,153,125,3,48},{30,240,204,160,3,48},
                         {85,220,153,80,5,51},{0,240,180,95,10,60}}};
}

bool valid_id(const char *id) {
    const size_t n=strlen(id);
    return n>0 && n<=ID_LEN && strcmp(id,"all") &&
        strspn(id,"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_.")==n;
}

static bool terminal(enum State s) {
    return s==DONE || s==UNREAD || s==ERROR_NEW || s==ERROR_UNREAD;
}
static void drop(Model *m,size_t i) {
    m->count--;
    memmove(m->sessions+i,m->sessions+i+1,(m->count-i)*sizeof(Session));
}
bool model_ack(Model *m,const char *id) {
    bool all=!strcmp(id,"all");
    if (!all && !valid_id(id)) return false;
    for (size_t i=m->count;i--;) {
        Session *s=m->sessions+i;
        if (terminal(s->state) && (all || !strcmp(s->id,id))) drop(m,i);
    }
    return true;
}
bool model_event(Model *m,const char *id,const char *name,const char *turn,int64_t now) {
    if (!valid_id(id) || (turn && !valid_id(turn))) return false;
    if (!strcmp(name,"ack")) return model_ack(m,id);
    enum State next;
    if (!strcmp(name,"running")) next=RUNNING;
    else if (!strcmp(name,"waiting")) next=WAITING;
    else if (!strcmp(name,"done")) next=DONE;
    else if (!strcmp(name,"error")) next=ERROR_NEW;
    else if (!strcmp(name,"cancel")) next=IDLE;
    else return false;
    size_t i=0;
    while (i<m->count && strcmp(id,m->sessions[i].id)) i++;
    if (next==IDLE) {
        if (i<m->count) drop(m,i);
        return true;
    }
    if (i==m->count) {
        if (i==MAX_SESSIONS) {
            size_t oldest=MAX_SESSIONS;
            for (size_t j=0;j<m->count;j++)
                if (terminal(m->sessions[j].state) &&
                    (oldest==MAX_SESSIONS || m->sessions[j].since<m->sessions[oldest].since)) oldest=j;
            if (oldest==MAX_SESSIONS) return false;
            i=oldest;
        } else m->count++;
    }
    Session *s=m->sessions+i;
    *s=(Session){.state=next,.since=now};
    strcpy(s->id,id);
    if (turn) strcpy(s->turn,turn);
    return true;
}

bool parse_lights(const char *p,Light *out,int count) {
    Light tmp[4];
    if (count!=1 && count!=4) return false;
    for (int i=0;i<count;i++) {
        int v[6];
        for (int j=0;j<6;j++) {
            while (*p==' ') p++;
            if (*p<'0' || *p>'9') return false;
            char *end;
            long x=strtol(p,&end,10);
            if (x>255 || (j==4 && (x<1 || x>60)) || (*end && *end!=' ' && *end!='\n')) return false;
            v[j]=(int)x;
            p=end;
        }
        tmp[i]=(Light){v[0],v[1],v[2],v[3],v[4],v[5]};
    }
    if (p[strspn(p," \n")]) return false;
    memcpy(out,tmp,count*sizeof(Light));
    return true;
}

static int index_of(enum State s) {
    if (s==RUNNING) return 0;
    if (s==WAITING) return 1;
    return (s==DONE || s==UNREAD) ? 2 : 3;
}
enum State model_active(const Model *m) {
    enum State best=IDLE;
    for (size_t i=0;i<m->count;i++) {
        enum State state=m->sessions[i].state;
        // Completed, unread tasks stay in the session list only.
        if (state!=UNREAD && state>best) best=state;
    }
    return best;
}
static int64_t earlier(int64_t a,int64_t b) {return a<b?a:b;}
bool model_preview(Model *m, enum State key, Light value, bool update, int64_t now) {
    if (update && (m->demo==IDLE || now>=m->extended)) return false;
    if (!update || key!=m->demo || key!=ERROR_NEW ||
        value.seconds!=m->preview.seconds || value.brightness!=m->preview.brightness) {
        m->started=now;
    } else if (value.dim!=m->preview.dim || value.speed!=m->preview.speed) {
        // Show the breathing phase immediately when editing its controls.
        m->started=now-1000*value.seconds;
    }
    m->demo=key;
    m->preview=value;
    int64_t change=m->started+1000*value.seconds;
    if (key==DONE) m->extended=change;
    else if (key==ERROR_NEW) m->extended=(now>change?now:change)+6000;
    else m->extended=now+10000;
    return true;
}
// Returns the next absolute monotonic deadline. No periodic idle timer.
int64_t model_tick(Model *m,int64_t now) {
    int64_t wake=INT64_MAX;
    for (size_t i=0;i<m->count;i++) {
        Session *s=m->sessions+i;
        if (s->state!=DONE && s->state!=ERROR_NEW) continue;
        int64_t end=s->since+1000*m->lights[index_of(s->state)].seconds;
        if (now>=end) s->state=(s->state==DONE)?UNREAD:ERROR_UNREAD;
        else wake=earlier(wake,end);
    }
    if (m->demo) {
        int64_t end=m->extended;
        if (m->demo==ERROR_NEW) {
            int64_t change=m->started+1000*m->preview.seconds;
            if (now<change) wake=earlier(wake,change);
        }
        if (now>=end) m->demo=IDLE;
        else wake=earlier(wake,end);
    }
    return wake;
}
Output model_output(const Model *m,int64_t now) {
    enum State s=m->demo ? m->demo : (m->paused ? IDLE : model_active(m));
    if (!s) return (Output){0};
    Light l=m->demo ? m->preview : m->lights[index_of(s)];
    bool solid=s==DONE || (s==ERROR_NEW && (!m->demo || now<m->started+1000*l.seconds));
    bool dim=s==ERROR_UNREAD || (s==ERROR_NEW && !solid);
    return (Output){true,solid,l.hue,l.sat,dim?l.dim:l.brightness,l.speed};
}
