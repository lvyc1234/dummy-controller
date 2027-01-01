// Real ESP REF1 HTTPS handlers, PSA ECDSA and SHA-256, simulated UART peer.
#define REF_TEST 1
#define main previous_service_main
#include "test_service.c"
#undef main
#undef start
#undef chunk
#undef finish
#undef reply
#undef vTaskDelay
#define pdMS_TO_TICKS(t) (t)
#define vTaskDelay(t) (tm+=(t))
#define UART_NUM_1 1
static char response[512],tx[1100],rx[256],state[16]="idle";
static size_t rpos,tpos,accepted;
static int parts,commits,cancels,requests,entries;
static bool reject_entry,stall_ack,stall_finish,unavailable,wrong_ack,corrupt;
static int reply(httpd_req_t *r,const char *status,const char *type,const char *body){
    strcpy(response,body);return atoi(status);
}
static int uart_flush_input(int u){rx[0]=0;rpos=0;return ESP_OK;}
static int uart_read_bytes(int u,uint8_t *c,int n,int ms){
    if(!rx[rpos]){tm+=ms;return 0;}
    *c=(uint8_t)rx[rpos++];return 1;
}
static int uart_write_bytes(int u,const char *p,size_t len){
    assert(u==1&&len+tpos<sizeof(tx));
    memcpy(tx+tpos,p,len);tpos+=len;
    if(tx[tpos-1]!='\n')return (int)len;
    tx[tpos-1]=0;tpos=0;requests++;
    if(!strcmp(tx,"?REF")){
        if(!unavailable)snprintf(rx,sizeof(rx),"ignored\nREF1 A 0.0.1 0.0.2 %s 0\r\n",state);
    }else if(!strcmp(tx,"!REF UPDATE ISOLATED")){
        entries++;
        if(reject_entry)strcpy(rx,"REF1 ERR BUSY\n");
        else if(!strcmp(state,"boot"))strcpy(rx,"REF1 READY\n");
        else {strcpy(rx,"REF1 REBOOT\n");strcpy(state,"boot");}
    }else if(!strncmp(tx,"REF1 START ",11)){
        assert(!strcmp(state,"boot")&&strlen(tx)==331);
        strcpy(rx,"REF1 READY\n");accepted=0;strcpy(state,"upload");
    }else if(!strncmp(tx,"REF1 DATA ",10)){
        assert(!strcmp(state,"upload"));
        char *ptr;
        assert(strtoul(tx+10,&ptr,10)==accepted&&*ptr==' ');
        ++ptr;
        size_t n=strlen(ptr)/2;assert(n>0&&n<=512&&n*2==strlen(ptr));
        if(!corrupt)for(size_t i=0;i<n;i++){
            char byte[3]={ptr[2*i],ptr[2*i+1],0};
            assert(strtoul(byte,NULL,16)==flash[accepted+i]);
        }
        accepted+=n;parts++;
        if(!stall_ack)snprintf(rx,sizeof(rx),"REF1 OK %lu\n",(unsigned long)accepted+wrong_ack);
    }else if(!strcmp(tx,"REF1 ABORT")){
        ++cancels;strcpy(rx,"REF1 ABORTED\n");strcpy(state,"idle");
    }else if(!strcmp(tx,"REF1 FINISH")||!strcmp(tx,"REF1 ROLLBACK")){
        ++commits;strcpy(state,"idle");if(!stall_finish)strcpy(rx,"REF1 REBOOT\n");
    }else assert(0);
    return (int)len;
}
#include "ref_bridge.inc"
static int send_ref(const char *path,const uint8_t *p,size_t n){
    httpd_req_t r={path,n,(uint8_t*)p};return ref_post(&r);
}
static int info(void){httpd_req_t r={"/api/ref",0,NULL};return ref_info(&r);}
#define begin() send_ref("/api/ref/start",data,160)
#define finish() send_ref("/api/ref/finish",NULL,0)
#define part(i,n) (offset=(i),send_ref("/api/ref/chunk",data+160+(i),n))
static void wait_idle(void){
    assert(phase==REF_WAIT&&ref_busy()&&busy());
    assert(info()==503);tm+=2100;ref_poll();assert(!busy());
}
static void send_all(size_t size){
    assert(begin()==200&&ref_busy()&&busy());
    assert(info()==200&&strstr(response,"\"state\":\"upload\""));
    assert(post("/api/ota/start",data,160)==409&&post("/api/wifi/try","test\npassword",13)==409);
    for(size_t i=0;i<size;i+=4096)assert(part(i,size-i>4096?4096:size-i)==200);
    assert(ref_written==size&&accepted==size);
}
int main(int argc,char **argv){
    assert(argc==2);
    FILE *f=fopen(argv[1],"rb");assert(f);
    size_t total=fread(data,1,sizeof(data),f);fclose(f);
    assert(total>=4256&&total<=392864);
    size_t size=total-160;memcpy(flash,data+160,size);
    assert(psa_crypto_init()==PSA_SUCCESS);service_init();
    ref_status_t s;
    assert(ref_status("REF1 B 0.0.0 - recovery 0",&s)&&ref_loader(&s)&&!ref_idle(&s));
    assert(ref_status("REF1 B 1.1.0 - idle 1",&s)&&ref_idle(&s)&&s.reason==1);
    assert(!ref_newer((const ref_header_t*)data,&s));
    assert(!ref_status("REF1 B 00.0.1 - idle 1",&s)&&!ref_status("REF1 B 0.0.0 - idle 1",&s));
    assert(!ref_status("REF1 A 1.0.0 - idle 3",&s)&&!ref_status("REF1 A 1.0.0 - idle 0 extra",&s));
    logged=false;assert(info()==401&&begin()==401);logged=true;
    origin=false;assert(begin()==403);origin=true;
    safety=false;assert(begin()==409);safety=true;
    for(int i=0;i<160;i++){data[i]^=1;assert(begin()==400);data[i]^=1;}
    assert(requests==0);
    unavailable=true;assert(info()==503&&begin()==503&&!entries);unavailable=false;
    assert(info()==200&&strstr(response,"\"valid\":true"));
    reject_entry=true;assert(begin()==409&&!busy());reject_entry=false;
    assert(begin()==200&&begin()==409&&part(1,100)==400&&!parts);wait_idle();
    assert(begin()==200&&part(0,4097)==400&&!parts);wait_idle();
    assert(begin()==200&&finish()==400&&!commits);wait_idle();
    assert(begin()==200);tm+=20000;ref_poll();wait_idle();
    assert(begin()==200);wifi_lost=true;ref_poll();wifi_lost=false;wait_idle();
    assert(begin()==200);logged=false;ref_poll();logged=true;wait_idle();
    assert(begin()==200&&send_ref("/api/ref/abort",NULL,0)==200);wait_idle();
    assert(cancels==7&&!commits);
    stall_ack=true;assert(begin()==200&&part(0,4096)==502&&parts==1);stall_ack=false;wait_idle();
    wrong_ack=true;assert(begin()==200&&part(0,4096)==502&&parts==2);wrong_ack=false;wait_idle();
    assert(!commits);
    corrupt=true;data[999]^=1;send_all(size);assert(finish()==400&&!commits);wait_idle();
    corrupt=false;data[999]^=1;
    strcpy(state,"boot");send_all(size);assert(finish()==200&&commits==1);wait_idle();
    stall_finish=true;send_all(size);assert(finish()==502&&commits==2);wait_idle();stall_finish=false;
    assert(send_ref("/api/ref/rollback",NULL,0)==200&&commits==3);wait_idle();
    printf("PASS REF1 PSA signature, 160 header mutations, %lu bytes, %d UART frames, ACK loss, digest, session, expiry, disconnect, abort, upgrade and rollback.\n",(unsigned long)size,parts);
    return 0;
}
