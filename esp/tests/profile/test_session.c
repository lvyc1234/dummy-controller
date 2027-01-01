// Login, session and pre-handshake code comes directly from main.c.
// Network, verifier, time and board I/O are replaced with deterministic fakes.
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <assert.h>
#ifdef _WIN32
#define strtok_r strtok_s
#define __atomic_store_n(p,v,m) (*(p)=(v))
#endif
typedef int esp_err_t;
typedef struct { const char *uri,*credential,*body; size_t content_len; int fd; } httpd_req_t;
typedef struct {int type;uint8_t *payload;size_t len;} httpd_ws_frame_t;
enum { ESP_OK=0, ESP_FAIL=-1, TRIAL=3, REF_WAIT=4, HTTPD_WS_TYPE_CLOSE=8, HTTPD_WS_CLIENT_WEBSOCKET=1,SHUT_RDWR=2 };
static int phase,server=1,owner=-1,live_fd=-1,failures,closed,notifications,nonce;
static bool control_active,resumable;
static char cookie[96];
static int64_t expiry,blocked;
static struct {const char *name;} account={"test"};
static int tm=1000;
#define now() tm
#define ref_busy() (phase==REF_WAIT)
#define ref_cancel() ((void)0)
#include "commands.h"
#define esp_fill_random(p,n) memset(p,++nonce,n)
#define wipe(p,n) memset(p,0,n)
#define same(a,b,n) (!memcmp(a,b,n))
#define httpd_ws_get_fd_info(s,fd) ((fd)==live_fd)
#define shutdown(fd,how) (closed=(fd))
#define busy() (phase!=0)
#define local_origin(r) true
#define MSG(status,msg) atoi(status)
#define cancel_upload() ((void)0)
#define httpd_resp_set_hdr(...) ((void)0)
#define httpd_req_to_sockfd(r) ((r)->fd)
enum { IPPROTO_TCP=6, TCP_NODELAY=1 };
static int tuned_fd=-1, tuned_count=0;
static int setsockopt(int fd,int level,int option,const void *value,size_t size){
    assert(fd==owner && level==IPPROTO_TCP && option==TCP_NODELAY);
    assert(size==sizeof(int) && *(const int*)value==1);
    tuned_fd=fd;++tuned_count;return 0;
}
#define uart_flush_input(...) ((void)0)
#define field_ok(s) (*(s) && strlen(s)<=64)
#define verify(s) (!strcmp(s,"fixture"))
#define update_account(...) false
static int httpd_req_recv(httpd_req_t *r,char *p,size_t len){
    memcpy(p,r->body,len);return (int)len;
}
static int httpd_req_get_hdr_value_str(httpd_req_t *r,const char *key,char *out,size_t n){
    const char *src=!strcmp(key,"Cookie")?r->credential:"text/plain";
    if(!src||strlen(src)>=n)return -1;
    strcpy(out,src);return 0;
}
static int httpd_ws_send_frame_async(int s,int fd,httpd_ws_frame_t *f){
    assert(s==server&&fd==owner&&f->type==8&&f->len>=2&&f->payload[0]*256+f->payload[1]==4001);
    ++notifications;return -1; // lost close message must not preserve control
}
#include "handlers.inc"
static void gear_tests(void){
    const char *write="#GEAR 0 50,-50,-50,-50,-50,-30 ISO 56E3";
    const char *bound="#GEAR 4294967295 -100,-100,-100,-100,-100,-100 ISO A081";
    assert(gear_crc("123456789",9)==0x29b1);
    assert(command_ok("?GEAR")&&!command_ok("?GEAR ")&&!command_ok("?GEAR\n!START"));
    assert(command_ok(write)&&command_ok("#GEAR 0 1,1,1,1,1,1 ISO 7341"));
    assert(command_ok(bound)&&command_ok("#GEAR 1 1,-1,100,-100,30,45 ISO B071"));
    uint32_t rev=0;
    int16_t axis[6]={0};
    assert(gear_parse_write(write,strlen(write),&rev,axis));
    assert(rev==0&&axis[0]==50&&axis[1]==-50&&axis[5]==-30);
    assert(gear_parse_write(bound,strlen(bound),&rev,axis));
    assert(rev==UINT32_MAX);
    for(unsigned j=0;j<6;j++)assert(axis[j]==-100);
    const char *bad[]={
        "#GEAR -1 1,1,1,1,1,1 ISO","#GEAR 01 1,1,1,1,1,1 ISO",
        "#GEAR 4294967296 1,1,1,1,1,1 ISO","#GEAR +1 1,1,1,1,1,1 ISO",
        "#GEAR 0 101,1,1,1,1,1 ISO","#GEAR 0 1,1,1,1,1,-101 ISO",
        "#GEAR 0 1,1,1,1,1,-0 ISO","#GEAR 0 0,1,1,1,1,1 ISO",
        "#GEAR 0 1,+1,1,1,1,1 ISO","#GEAR 0 1,-01,1,1,1,1 ISO",
        "#GEAR 0 1,1,1.0,1,1,1 ISO","#GEAR 0 1,1,1,1,1,1,1 ISO",
        "#GEAR 0 10,10,1,1,1 ISO","#GEAR 0 1,1,1,1,1,1, ISO",
        "#GEAR 0 1,1,1,1,1,1, ISO ","#GEAR 0 1,1,1,1,1,1\n!START ISO",
        "#GEAR 0 1,1,1,1,1,1  ISO","#GEAR 0 50,-50,-50,-50,-50,-30"
    };
    char line[64];
    for(unsigned j=0;j<sizeof(bad)/sizeof(bad[0]);j++){
        snprintf(line,sizeof(line),"%s %04X",bad[j],(unsigned)gear_crc(bad[j],strlen(bad[j])));
        assert(!command_ok(line));
    }
    assert(!command_ok("#GEAR 0 50,-50,-50,-50,-50,-30 ISO 56e3"));
    assert(!command_ok("#GEAR 0 50,-50,-50,-50,-50,-30 ISO 56E3\r!START"));
    for(size_t i=0;i<strlen(write);i++){
        assert(!gear_parse_write(write,i,&rev,axis));
        strcpy(line,write);
        line[i]^=1;
        assert(!command_ok(line));
        line[i]=0;
        assert(!gear_parse_write(line,strlen(write),&rev,axis));
    }
    assert(rev==UINT32_MAX&&axis[0]==-100&&axis[5]==-100);
    assert(!command_allowed("?GEAR",true)&&!command_allowed(write,true));
    assert(command_allowed("?GEAR",false)&&command_allowed(write,false));
    puts("PASS: six motor ratios, directions, bounds, revision, CRC and maintenance exclusion");
}
int main(void){
    gear_tests();
    httpd_req_t login={"/login",NULL,"test\nfixture",12,1};
    assert(post(&login)==200);
    char first[96]; strcpy(first,cookie);
    httpd_req_t old={"/ws",first,NULL,0,10};
    assert(pre_ws(&old)==0);live_fd=10;
    assert(tuned_count==1&&tuned_fd==10);
    assert(connected()&&control_active&&owner==10);
    assert(command_ok("?J6") && command_ok("?REF") && command_ok("?STATE"));
    assert(command_ok("&0,-73,35,0,-120,720,5"));
    const char *bad[]={"#ZG PING","#ZG LEARN3","#ZG LEARN5","#ZG HAND5","#ZG GUIDE5",
        "#ZG FREE","#ZG DIAG5","#ZG REFERENCE","#ZG RETEST5","#ZG STOP","?ZG","?ZGREST",
        "?ZGJ3","?J3G","^0,0,90,0,0,2","~0,0,90,0,0,3","=0,0,90,0,0,4",
        "?STATE\n!START","?STATE ","?STATEextra","!START\n!DISABLE","?STATE\r"};
    for(unsigned i=0;i<sizeof(bad)/sizeof(*bad);i++){
        assert(!command_allowed(bad[i],false));
        assert(!command_allowed(bad[i],true));
    }
    assert(command_allowed("!DISABLE",true)&&command_allowed("!STOP",true));
    assert(!command_allowed("?STATE",true)&&!command_allowed("!START",true));
    assert(!command_allowed("&0,0,90,0,0,0,4",true));
    assert(!command_ok("!REF UPDATE ISOLATED")&&!command_ok("REF1 ROLLBACK")&&!command_ok("REF1 FINISH"));
    assert(!command_ok("REF1 ABORT")&&!command_ok("REF1 START ")&&!command_ok("#ZG PING\n!START"));
    login.body="test\ninvalid";
    assert(post(&login)==401&&auth(&old)&&connected()&&!notifications&&!closed);
    login.body="test\nfixture";phase=2;
    assert(post(&login)==409&&auth(&old)&&connected());
    phase=0;assert(post(&login)==200);
    assert(notifications==1&&closed==10&&!control_active&&owner==-1&&!auth(&old));
    assert(pre_ws(&old)==-1);
    httpd_req_t fresh={"/ws",cookie,NULL,0,11};
    assert(pre_ws(&fresh)==0);live_fd=11;
    old.uri="/logout";assert(post(&old)==401&&owner==11&&connected()&&auth(&fresh));
    assert(pre_ws(&fresh)==-1);
    assert(tuned_count==2&&tuned_fd==11);
    fresh.uri="/logout";assert(post(&fresh)==200&&!active()&&closed==11);
    puts("PASS: valid handover, lost notification, invalid login, maintenance, stale cookie, duplicate WSS and logout");
    return 0;
}
