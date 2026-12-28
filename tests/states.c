#include "../core/state.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

int main(void) {
    Model m;
    model_init(&m);
    assert(!model_output(&m,0).active);
    assert(model_tick(&m,0)==INT64_MAX);
    assert(!model_event(&m,"bad id","running",NULL,10));
    assert(!model_event(&m,"a","idle",NULL,10));
    assert(model_event(&m,"a","running",NULL,100));
    assert(model_output(&m,100).brightness==153 && !model_output(&m,100).solid);
    assert(model_event(&m,"b","done","turn",200));
    assert(model_tick(&m,1000)==3200 && model_active(&m)==DONE && model_output(&m,1000).solid);
    assert(model_event(&m,"c","waiting",NULL,1100));
    assert(model_event(&m,"d","error",NULL,1200));
    assert(model_active(&m)==WAITING);
    assert(model_event(&m,"c","cancel",NULL,1250));
    assert(model_active(&m)==ERROR_NEW);
    assert(model_tick(&m,3200)==11200 && m.sessions[1].state==UNREAD);
    assert(model_tick(&m,11200)==INT64_MAX && model_active(&m)==ERROR_UNREAD);
    assert(!model_output(&m,11200).solid && model_output(&m,11200).brightness==60);
    model_ack(&m,"d");
    assert(model_active(&m)==RUNNING);
    assert(model_event(&m,"a","cancel",NULL,11500));
    assert(model_active(&m)==UNREAD && model_output(&m,11500).brightness==51);
    model_ack(&m,"all");
    assert(m.count==0);
    m.paused=true;
    model_event(&m,"a","running",NULL,12000);
    assert(!model_output(&m,12000).active);
    assert(model_preview(&m,DONE,m.lights[2],false,12000));
    assert(model_output(&m,12000).solid && model_tick(&m,12000)==15000);
    assert(!model_output(&m,15000).solid && model_tick(&m,15000)==21000);
    assert(model_tick(&m,21000)==INT64_MAX && !model_output(&m,21000).active);
    Light l=m.lights[2];
    assert(!model_preview(&m,DONE,l,true,22000));
    assert(model_preview(&m,DONE,l,false,22000));
    l.hue++;
    assert(model_preview(&m,DONE,l,true,24000) && model_tick(&m,24000)==25000);
    l.dim++;
    assert(model_preview(&m,DONE,l,true,24100) && !model_output(&m,24100).solid);
    assert(model_output(&m,24100).brightness==l.dim);
    l.hue++;
    assert(model_preview(&m,DONE,l,true,27000) && model_tick(&m,27000)==33000);
    l.seconds=1;
    assert(model_preview(&m,DONE,l,true,28000) && model_output(&m,28000).solid);
    assert(!model_preview(&m,DONE,l,true,35000));
    assert(!parse_lights("100 100 100 100 1 1 trailing",&m.preview,1));
    assert(!parse_lights("100 100 256 100 1 1",&m.preview,1));
    assert(!parse_lights("100 100 125 100 0 1",&m.preview,1));
    puts("state transitions, priorities, deadlines, preview and input validation passed");
}
