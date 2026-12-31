// SPDX-License-Identifier: GPL-2.0-only
/* Host-only fault-injection tests. No device access. */
#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <errno.h>
static unsigned int regs[256], calls, fail_at, trigger_fault, latched, on_events;
static unsigned long long clock_us;
static int failed(void){ return ++calls==fail_at; }
static int lamp_read(unsigned int i, unsigned int *val){
	if(failed())return -EIO;
	*val=regs[i];
	return 0;
}
static int lamp_bits(unsigned int i, unsigned int mask, unsigned int val){
	int fail=failed();
	assert(i==0x47||i==0x46||i==0x41||i==0x42||i==0x5c||i==0xe4);
	if(i==0xe4){ assert(latched); latched=0; }
	if(i==0x42)assert(val<=9);
	if(fail)return -EIO;
	regs[i]=(regs[i]&~mask)|(mask&val);
	if(regs[0x47]){
		assert(regs[0x47]==0x80 && !regs[0xe4] && regs[0x41]==0x0f);
		if(i==0x47)assert(regs[0x42]<=9 && regs[0x43]==0);
		if(i==0x47)on_events++;
	}
	return 0;
}
static int lamp_latch(void){
	if(failed())return -EIO;
	latched=1;
	return 0;
}
static void pause_us(unsigned int lo, unsigned int hi){
	(void)lo;
	clock_us+=hi;
	if(trigger_fault && clock_us>=trigger_fault)regs[8]=1;
}
#include "sequence.h"

static void fresh(void){
	clock_us=calls=fail_at=trigger_fault=latched=on_events=0;
	fault=restored=bad_index=0;
	touched=false;
	memset(regs,0,sizeof(regs));
	for(unsigned int i=0;i<sizeof(idle_table)/2;i++)
		regs[idle_table[i][0]]=idle_table[i][1];
}

static int cycle(unsigned int a, unsigned int b){
    int rc = start_lamp(a), off;
    if(rc)return rc;
    assert(regs[0x42]==a-1);
    pause_us(48000,52000);
    rc=adjust_lamp(a,b);
    if(!rc)rc=verify_on(b);
    if(!rc)assert(regs[0x42]==b-1 && !regs[0x43] && on_events);
    off=finish_lamp();
    return rc?rc:off;
}
int main(void){
    assert(LAMP_MAX_CODE==9 && LAMP_MAX_LEVEL*LAMP_STEP_UA==125000);
    fresh();
    assert(start_lamp(0)==-ERANGE && start_lamp(11)==-ERANGE && !calls);
    assert(!cycle(10,1));
    assert(on_events==2 && restored && !check_idle());
    unsigned int checked=0;
    for(unsigned int a=1;a<=10;a++)for(unsigned int b=1;b<=10;b++){
      fresh();
      assert(!cycle(a,b));
      unsigned int n=calls;
      assert(on_events==1U+(a!=b) && restored && !check_idle());
      for(unsigned int i=1;i<=n;i++){
        fresh();fail_at=i;
        assert(cycle(a,b));
        assert(on_events<=2 && !regs[0x47] && (!touched || restored) && !check_idle());
        checked++;
      }
    }
    for(unsigned int i=0;i<sizeof(idle_table)/2;i++){
        fresh();regs[idle_table[i][0]]^=1;
        assert(cycle(10,1) && !on_events && !touched);
    }
    fresh();regs[8]=1;assert(cycle(10,1) && !touched);
    fresh();trigger_fault=12000;
    assert(cycle(10,1) && on_events==1 && !regs[0x47] && regs[0x46]==0x60 && fault);
    fresh();assert(!start_lamp(10));regs[0x47]=0;
    assert(verify_on(10) && !finish_lamp() && !check_idle());
    fresh();assert(!start_lamp(10));regs[0x42]=0;
    assert(verify_on(10) && !finish_lamp() && !check_idle());
    fresh();assert(!start_lamp(10));regs[0xe4]=1;
    assert(verify_on(10) && !finish_lamp() && !check_idle());
    fresh();assert(!start_lamp(10));
    assert(adjust_lamp(10,11)==-ERANGE && adjust_lamp(10,0)==-ERANGE);
    for(unsigned int n=0;n<72000;n++){pause_us(49000,50000);assert(!verify_on(10));}
    assert(on_events==1 && !finish_lamp() && !check_idle());
    fresh();for(int i=0;i<2000;i++){assert(!cycle(1+i%10,10-i%10));assert(restored && !check_idle());}
    assert(on_events==4000);
    printf("PASS %u single faults, %zu initial mismatches, live fault / external off and %u enables\n",
           checked,sizeof(idle_table)/2+1,on_events);
}
