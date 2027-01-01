#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#define MAX_SESSIONS 96
#define ID_LEN 80
#define OPENCODE_PREFIX "oc."
enum State { IDLE, UNREAD, EXTENDED, RUNNING, DONE, ERROR_UNREAD, ERROR_NEW, WAITING, PINNED, STATE_COUNT };
enum Priority { NORMAL, ARMED, HELD };
enum AgentSource { CODEX_SOURCE=1, OPENCODE_SOURCE=2 };
typedef struct { int hue, sat, brightness, speed, seconds, dim, idle_seconds; } Light;
typedef struct {
    char id[ID_LEN+1], turn[ID_LEN+1];
    enum State state;
    int64_t since;
    enum Priority priority;
    bool cli, held_cli;
} Session;
typedef struct {
    Session sessions[MAX_SESSIONS];
    size_t count;
    Light lights[4], preview;
    enum State demo;
    int64_t started, extended;
    unsigned muted_sources;
    bool paused;
} Model;
typedef struct { bool active, solid; int hue, sat, brightness, speed; } Output;

extern const char *const states[];
extern const enum State keys[];
void model_init(Model *m);
bool valid_id(const char *id);
enum AgentSource session_source(const char *id);
bool model_event_from(Model *m, const char *id, const char *name, const char *turn, int64_t now, bool cli);
static inline bool model_event(Model *m, const char *id, const char *name, const char *turn, int64_t now) {
    return model_event_from(m,id,name,turn,now,false);
}
bool model_priority(Model *m,const char *id,enum Priority expected,enum Priority next);
bool model_ack(Model *m, const char *id);
bool parse_lights(const char *input, Light *lights, int count);
enum State model_active(const Model *m);
bool model_preview(Model *m, enum State key, Light value, bool update, int64_t now);
int64_t model_tick(Model *m, int64_t now);
Output model_output(const Model *m, int64_t now);
