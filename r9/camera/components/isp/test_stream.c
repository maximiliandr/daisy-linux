// SPDX-License-Identifier: GPL-2.0-only
/* Host-only control-loop harness. Links the real search policy, no device API. */
#include <assert.h>
#include <stdbool.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
typedef uint16_t u16;
typedef unsigned long long u64;
#ifndef BF_LIMIT
#define BF_LIMIT 64
#endif
#define GENMASK_ULL(h,l) ((UINT64_MAX>>(63-(h))) & (UINT64_MAX<<(l)))
#define ARRAY_SIZE(a) (sizeof(a)/sizeof((a)[0]))
#define max(x,y) ((x)>(y)?(x):(y))
#define min(x,y) ((x)<(y)?(x):(y))
#define V4L2_CID_FOCUS_ABSOLUTE 1
#define scnprintf snprintf
static struct {u64 obs[BF_LIMIT][4]; unsigned count,unfilled,repeats,torn;} focus;
static char outcome[900];
static struct v4l2_ctrl {unsigned minimum,maximum,step,value;} motor;
struct sensor {struct v4l2_ctrl *ctrl_handler;};
struct input_path {struct sensor *sd[4];};
static u64 nanoseconds;
static int motor_error;
static u64 ktime_get_ns(void) {return nanoseconds;}
static struct v4l2_ctrl *v4l2_ctrl_find(struct v4l2_ctrl *h,int id)
{ assert(id==V4L2_CID_FOCUS_ABSOLUTE); return h; }
static unsigned v4l2_ctrl_g_ctrl(struct v4l2_ctrl *c) {return c->value;}
static int v4l2_ctrl_s_ctrl(struct v4l2_ctrl *c,unsigned v)
{
    assert(v>=262 && v<=524);
    if (motor_error) return -EIO;
    c->value=v;
    return 0;
}
#include <stdlib.h>
#include <limits.h>
static bool fast, secondary;
static unsigned width;
#define OW width
#define OH ((width/4)*3)
#define BF_AT(i) focus.obs[(i) % BF_LIMIT]
#define SENSOR_LIMIT (fast ? 935U : 2405U)
#include "kernel/r8_focus.h"
#include "kernel/meter.h"
#include "kernel/visibility.h"

static void one(unsigned w, int hz, int front, int scene, unsigned start)
{
    struct sensor sensor = {&motor};
    struct input_path path = {.sd={0,0,0,&sensor}};
    width=w;
    fast=hz==60;
    secondary=(front==2);
    size_t ysize=OW*OH;
    unsigned char *ptr=malloc(ysize*3/2);
    assert(ptr);
    memset(ptr,128,ysize*3/2);
    /* Just under a 4:3 frame, without padding, so ASan catches bad UV offsets. */
    for(unsigned y=0;y<OH;y++) for(unsigned x=0;x<OW;x++)
        ptr[y*OW+x]=scene==0?16:scene==1?235:scene==2?107:
            104+((((x+y)/3)&1)?40:-40);
    struct photo_state photo=initial_light(front,0);
    struct r8_selection r0={.positions={393,262,328,459,524},.used=5,.lens=393,.best=393,.start=20,.step=10};
    gate_af=(struct focus_gate){.next=start+20,.keep=393};
    r8af=r0;
    motor=(struct v4l2_ctrl){262,524,1,393};
    memset(&focus,0,sizeof focus);
    memset(outcome,0,sizeof outcome);
    nanoseconds=0;
    for(unsigned n=start+1;n<=start+320;n++){
        /* Model the last clear poll one nominal frame earlier. */
        r8_bf_clear_ns=nanoseconds;
        nanoseconds+=1000000000U/hz;
        int diff=(int)motor.value-344;
        BF_AT(n-1)[1]=120000-diff*diff;
        focus.count=n;
        struct photo_report r=meter_next(&photo,front,0,gate_af.scanning,n,ptr,ptr+ysize);
        assert(r.frame==(u16)n && sizeof(r)==32);
        assert(photo.exp>=16 && photo.exp<=(front?1800:SENSOR_LIMIT));
        assert(photo.gain<=(front?1024:(fast ? 480 : 448)));
        if(secondary)assert(photo.exp>=48 && photo.exp<=960 && photo.gain>=32 && photo.gain<=128);
        if(!front){
            int rc=guarded_search(&path,af_visibility(ptr),&r,UINT_MAX-4096);
            assert(!rc && r.samples==motor.value);
            if(scene<3)assert(!(r.flags&(AF_LOCKED|AF_SCANNING|AF_VISIBLE)));
        }
    }
    if(!front && fast && scene==0) assert(photo.gain==480 && photo.exp==935);
    if(!front && scene==3){
        if(!gate_af.locked || motor.value!=344)
            fprintf(stderr,"w=%u hz=%d start=%u visible=%u attempts=%u lost=%u exp=%u gain=%u pos=%u\n",w,hz,start,af_visibility(ptr),gate_af.attempts,gate_af.dropped,photo.exp,photo.gain,motor.value);
        assert(gate_af.locked && motor.value==344);
    }
    guarded_result();
    free(ptr);
}
int main(void)
{
    unsigned count=0;
    for(int m=1;m<=3;m++)for(int f=0;f<=2;f++)for(int hz=30;hz<=60;hz+=30){
        if(f && (m==3 || hz==60))continue;
        for(int scene=0;scene<4;scene++)for(unsigned start=0;start<=65480;start+=65480) {
           one(m*640,hz,f,scene,start);
           count++;
        }
    }
    printf("%u cases, %u frames. AE, WB, focus ring & 16-bit wrap OK\n",count,320*count);
}
