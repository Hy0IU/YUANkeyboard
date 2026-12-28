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
    assert(model_tick(&m,1000)==5200 && model_active(&m)==DONE && model_output(&m,1000).solid);
    assert(model_event(&m,"c","waiting",NULL,1100));
    assert(model_event(&m,"d","error",NULL,1200));
    assert(model_active(&m)==WAITING);
    assert(model_event(&m,"c","cancel",NULL,1250));
    assert(model_active(&m)==ERROR_NEW);
    assert(model_tick(&m,5200)==11200 && m.sessions[1].state==UNREAD);
    assert(model_tick(&m,11200)==INT64_MAX && model_active(&m)==ERROR_UNREAD);
    assert(!model_output(&m,11200).solid && model_output(&m,11200).brightness==60);
    model_ack(&m,"d");
    assert(model_active(&m)==RUNNING);
    assert(model_event(&m,"a","cancel",NULL,11500));
    assert(model_active(&m)==IDLE && !model_output(&m,11500).active);
    assert(m.count==1 && m.sessions[0].state==UNREAD);
    model_ack(&m,"all");
    assert(m.count==0);
    // Two completions keep independent deadlines. Neither unread task reclaims the LEDs.
    assert(model_event(&m,"a","running",NULL,12000));
    assert(model_event(&m,"b","done","turnB",13000));
    assert(model_event(&m,"c","done","turnC",14000));
    assert(model_tick(&m,17999)==18000 && model_output(&m,17999).solid);
    assert(model_tick(&m,18000)==19000 && model_active(&m)==DONE);
    assert(model_tick(&m,19000)==INT64_MAX && model_active(&m)==RUNNING);
    assert(model_output(&m,19000).hue==m.lights[0].hue);
    assert(model_event(&m,"a","cancel",NULL,19001));
    assert(m.count==2 && !model_output(&m,19001).active);
    model_ack(&m,"all");
    m.paused=true;
    model_event(&m,"a","running",NULL,20000);
    Light l=m.lights[2];
    assert(model_preview(&m,DONE,l,false,20000));
    assert(model_tick(&m,24999)==25000 && model_output(&m,24999).solid);
    assert(model_tick(&m,25000)==INT64_MAX && !model_output(&m,25000).active);
    assert(!model_preview(&m,DONE,l,true,25001));
    assert(model_preview(&m,DONE,l,false,26000));
    l.seconds=1;
    assert(model_preview(&m,DONE,l,true,26500));
    assert(model_tick(&m,27499)==27500 && model_output(&m,27499).solid);
    assert(model_tick(&m,27500)==INT64_MAX && !model_output(&m,27500).active);

    // Errors keep their independent solid and dim breathing stages.
    l=m.lights[3];
    l.seconds=3;
    assert(model_preview(&m,ERROR_NEW,l,false,28000));
    l.hue++;
    assert(model_preview(&m,ERROR_NEW,l,true,30000) && model_tick(&m,30000)==31000);
    assert(model_output(&m,30999).solid && !model_output(&m,31000).solid);
    assert(model_tick(&m,31000)==37000 && model_output(&m,31000).brightness==l.dim);
    l.dim++;
    assert(model_preview(&m,ERROR_NEW,l,true,32000) && model_tick(&m,32000)==38000);
    assert(model_output(&m,32000).brightness==l.dim);
    assert(!model_preview(&m,ERROR_NEW,l,true,38000));
    assert(!parse_lights("100 100 100 100 1 1 trailing",&m.preview,1));
    assert(!parse_lights("100 100 256 100 1 1",&m.preview,1));
    assert(!parse_lights("100 100 125 100 0 1",&m.preview,1));
    model_init(&m);
    model_event(&m,"a","running",NULL,0);
    model_event(&m,"b","waiting",NULL,0);
    model_event(&m,"c","error",NULL,0);
    model_event(&m,"d","done",NULL,0);
    assert(!model_priority(&m,"d",NORMAL,ARMED));
    assert(model_priority(&m,"a",NORMAL,ARMED));
    assert(model_active(&m)==WAITING);
    assert(model_preview(&m,RUNNING,m.lights[0],false,0));
    model_event(&m,"a","done","a1",10);
    assert(model_active(&m)==PINNED && !m.demo);
    assert(!model_preview(&m,RUNNING,m.lights[0],false,11));
    assert(model_tick(&m,86400000)==INT64_MAX);
    Output green=model_output(&m,86400000);
    assert(green.active && green.solid && green.hue==85 && green.sat==255);
    assert(green.brightness==m.lights[2].brightness);
    assert(!model_priority(&m,"b",HELD,NORMAL));
    model_ack(&m,"all");
    assert(model_active(&m)==PINNED);
    model_event(&m,"a","running",NULL,86400001);
    assert(model_active(&m)==PINNED);
    assert(model_priority(&m,"a",HELD,NORMAL));
    assert(model_active(&m)==WAITING);
    model_event(&m,"b","cancel",NULL,86400002);
    assert(model_active(&m)==RUNNING);
    assert(model_priority(&m,"a",NORMAL,ARMED));
    model_event(&m,"a","error","a2",86400003);
    assert(model_active(&m)==ERROR_NEW && m.sessions[0].priority==NORMAL);
    model_event(&m,"a","running",NULL,86400004);
    assert(model_priority(&m,"a",NORMAL,ARMED));
    model_event(&m,"a","cancel",NULL,86400005);
    assert(!m.count && model_active(&m)==IDLE);
    puts("state transitions, priorities, deadlines, preview and input validation passed");
}
