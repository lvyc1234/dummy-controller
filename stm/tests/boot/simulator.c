/* Host-only flash emulator. No serial ports or device libraries. */
#include "boot.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <setjmp.h>
#include <assert.h>
#define BASE 0x08000000u
#define LIMIT 0x080E0000u
static uint8_t mem[1024*1024];
static unsigned now;
static int remaining=-1,fault;
static boot_t state;
static char response[128];
static jmp_buf power;

static void guarded(uint32_t addr,size_t n) {
    assert(addr>=LOG_A && addr<LIMIT && n<=LIMIT-addr);
    if (state.running!=SLOT_NONE) {
        const uint32_t base=APP_BASE(state.running);
        assert(addr+n<=base || addr>=base+0x60000u);
    }
}
const uint8_t *flash_read(uint32_t addr) {
    assert(addr>=LOG_A && addr<LIMIT);
    return mem+(addr-BASE);
}
static int fail(void) {
    if (remaining<0) return 0;
    if (remaining--==0) return fault;
    return 0;
}
static int writes;
bool flash_write(uint32_t addr,const void *data,size_t n) {
    guarded(addr,n);
    const uint8_t *p=data;
    const int f=fail();
    writes++;
    size_t len=(f==1||f==2)?n/2:n;
    for (size_t i=0;i<len;i++) {
        assert((mem[addr-BASE+i]&p[i])==p[i]);
        mem[addr-BASE+i]&=p[i];
    }
    if (f==1 || f==3) longjmp(power,1);
    return f!=2 && f!=4;
}
bool flash_erase(unsigned sector) {
    assert(sector>=3 && sector<=10);
    uint32_t addr=sector==3?LOG_A:sector==4?LOG_B:LOG_END+(sector-5)*0x20000u;
    size_t n=sector==3?0x4000:sector==4?0x10000:0x20000;
    guarded(addr,n);
    const int f=fail();
    writes++;
    memset(mem+(addr-BASE),255,(f==1||f==2)?n/2:n);
    if (f==1 || f==3) longjmp(power,1);
    return f!=2 && f!=4;
}
uint32_t clock_ms(void) {return now;}
void wdg_feed(void) {}
static unsigned last_port;
void send_reply(unsigned p,const char *s) {
    assert(strlen(s)<sizeof response);
    strcpy(response,s);
    last_port=p;
}
void inject(int count,int kind) {remaining=count;fault=kind;}
void restore(const void *image) {memcpy(mem,image,sizeof mem);now=0;remaining=-1;writes=0;}
void backup(void *image) {memcpy(image,mem,sizeof mem);}
int reset(unsigned seq) {
    response[0]=0;
    if (setjmp(power)) return -2;
    boot_receive(&state,UART_PORT,-2);
    boot_receive(&state,USB_PORT,-2);
    boot_init(&state,seq);
    return state.running==SLOT_NONE?-1:(int)state.running;
}
const char *wire(unsigned port,const void *p,size_t n) {
    response[0]=0;
    last_port=0;
    if (setjmp(power)) return "POWER";
    for (size_t i=0;i<n;i++) boot_receive(&state,port,((const uint8_t *)p)[i]);
    assert(!last_port || last_port==port);
    return response;
}
void tick(unsigned ms) {now+=ms;boot_poll(&state);}
unsigned active(void) {return state.record.active;}
unsigned trial(void) {return state.record.state==TRYING;}
unsigned sequence(void) {return state.record.seq;}
unsigned version(void) {return state.record.version;}
unsigned previous(void) {return state.record.previous;}
unsigned reason(void) {return state.record.reason;}
unsigned latest(void) {return state.latest;}
unsigned reboot(void) {return state.reboot;}
unsigned owner(void) {return state.owner;}
unsigned written(void) {return state.written;}
int writecount(void) {return writes;}
