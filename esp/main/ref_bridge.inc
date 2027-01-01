// Included by main.c after service.inc. All UART4 requests, WSS handling,
// session changes and timeouts run on one HTTPS task. Never mix a WebSocket
// command into a maintenance transaction or retry a destructive operation.
#include "ref_protocol.h"
static ref_header_t ref_header;
static ref_status_t ref_snapshot;
static psa_hash_operation_t ref_hash=PSA_HASH_OPERATION_INIT;
static uint32_t ref_written;
static int64_t ref_started,ref_part,ref_restarted,ref_check;
static bool ref_busy(void){return phase==REF_UPLOAD||phase==REF_WAIT;}
static bool ref_live(void){return active()&&link_up&&!wifi_lost;}
static bool ref_expired(void){
    return !ref_live()||now()-ref_part>=20000||now()-ref_started>=590000;
}
static bool ref_send(const char *cmd){
    size_t n=strlen(cmd);
    return uart_write_bytes(UART_NUM_1,cmd,n)==(int)n&&uart_write_bytes(UART_NUM_1,"\n",1)==1;
}
static bool ref_exchange(const char *cmd,char line[96],unsigned timeout){
    // Discard stale replies before sending the next independent line.
    if(!ref_live()||uart_flush_input(UART_NUM_1)!=ESP_OK||!ref_send(cmd))return false;
    size_t n=0;
    bool bad=false,cr=false;
    int64_t end=now()+timeout;
    while(now()<end&&ref_live()){
        uint8_t c;
        if(uart_read_bytes(UART_NUM_1,&c,1,pdMS_TO_TICKS(20))!=1)continue;
        if(c=='\n'){
            line[n]=0;
            if(!bad&&!strncmp(line,"REF1 ",5))return true;
            n=0;bad=cr=false;
        }else if(cr)bad=true;
        else if(c=='\r')cr=true;
        else if(c<32||c>126||n==95)bad=true;
        else if(!bad)line[n++]=(char)c;
    }
    return false;
}
static bool ref_expect(const char *cmd,const char *expected,unsigned timeout){
    char line[96];
    return ref_exchange(cmd,line,timeout)&&!strcmp(line,expected);
}
static bool ref_query(ref_status_t *s){
    char line[96];
    return ref_exchange("?REF",line,250)&&ref_status(line,s);
}
static void ref_wait(void){
    psa_hash_abort(&ref_hash);
    ref_written=0;
    ref_restarted=now();ref_check=now()+1500;
    phase=REF_WAIT;
}
static void ref_cancel(void){
    if(phase!=REF_UPLOAD)return;
    // On link loss the local UART is still available. No retry: if the
    // command is lost, the bootloader has its own independent timeout.
    ref_send("REF1 ABORT");
    ref_wait();
}
static void ref_poll(void){
    if(phase==REF_UPLOAD&&ref_expired())ref_cancel();
    if(phase!=REF_WAIT)return;
    if(now()-ref_restarted>=65000){phase=IDLE;return;}
    if(now()<ref_check||!ref_live())return;
    ref_check=now()+2000;
    ref_status_t s;
    if(ref_query(&s)&&(ref_idle(&s)||!strcmp(s.state,"recovery")))phase=IDLE;
}
static esp_err_t ref_info(httpd_req_t *r){
    if(!auth(r)||!ref_live())return MSG("401 Unauthorized","login required");
    if((busy()&&!ref_busy()))return MSG("409 Conflict","maintenance");
    ref_status_t s;
    if(phase==REF_UPLOAD){
        if(ref_expired()){ref_cancel();return MSG("408 Request Timeout","expired");}
        s=ref_snapshot;
        s.previous[0]=0;
        strcpy(s.state,"upload");
    }else{
        if((phase==REF_WAIT&&now()-ref_restarted<1000)||!ref_query(&s))
            return MSG("503 Service Unavailable","REF1 unavailable");
        if(phase==REF_WAIT&&(ref_idle(&s)||!strcmp(s.state,"recovery")))phase=IDLE;
    }
    char b[288];
    snprintf(b,sizeof(b),"{\"model\":\"DUMMY-F405RG\",\"slot\":\"%c\",\"version\":\"%s\","
        "\"previous\":\"%s\",\"valid\":%s,\"state\":\"%s\",\"capacity\":%d,"
        "\"written\":%lu,\"reason\":%u}",s.slot,s.version,s.previous,
        ref_idle(&s)?"true":"false",s.state,REF_MAX_SIZE,(unsigned long)ref_written,s.reason);
    return reply(r,"200 OK","application/json",b);
}
static esp_err_t ref_commit(httpd_req_t *r,const char *cmd){
    // Lost final ACK is ambiguous. Re-query slot + version instead of
    // automatically aborting/replaying a potentially committed switch.
    char line[96];
    bool ack=ref_exchange(cmd,line,10000);
    if(ack&&!strcmp(line,"REF1 REBOOT")){ref_wait();return MSG("200 OK","restarting");}
    if(ack&&!strncmp(line,"REF1 ERR ",9))ref_cancel();
    else ref_wait();
    return MSG("502 Bad Gateway","verify REF1 slot and version");
}
static esp_err_t ref_begin(httpd_req_t *r,bool rollback){
    if(rollback){
        if(r->content_len)return MSG("400 Bad Request","body must be empty");
    }else if(r->content_len!=sizeof(ref_header)||!read_part(r,&ref_header,sizeof(ref_header))||
             !ref_signature(&ref_header))return MSG("400 Bad Request","invalid REF1 header");
    ref_status_t before;
    if(!ref_query(&before))return MSG("503 Service Unavailable","REF1 unavailable");
    if((!ref_idle(&before)&&!ref_loader(&before))||
        (rollback?!before.previous[0]:!ref_newer(&ref_header,&before)))
        return MSG("409 Conflict","REF1 slot, state or version");

    expiry=now()+900000;
    phase=REF_UPLOAD;
    ref_written=0;
    char line[96];
    if(!ref_exchange("!REF UPDATE ISOLATED",line,2000)||
       (strcmp(line,"REF1 REBOOT")&&strcmp(line,"REF1 READY"))){
        phase=IDLE;
        return MSG("409 Conflict","REF1 busy or no maintenance response");
    }
    if(!strcmp(line,"REF1 REBOOT"))vTaskDelay(pdMS_TO_TICKS(300));
    bool ready=false;
    int64_t limit=now()+8000;
    while(ref_live()&&now()<limit){
        int64_t t=now();
        if(ref_query(&ref_snapshot)&&ref_loader(&ref_snapshot)){ready=true;break;}
        int64_t remaining=250-(now()-t);
        if(remaining>0)vTaskDelay(pdMS_TO_TICKS(remaining));
    }
    if(!ready||ref_snapshot.slot!=before.slot||strcmp(ref_snapshot.version,before.version)||
       (rollback&&strcmp(ref_snapshot.previous,before.previous))){
        ref_cancel();
        return MSG("502 Bad Gateway","REF1 bootloader not ready or slot changed");
    }
    if(rollback)return ref_commit(r,"REF1 ROLLBACK");
    char start[336]="REF1 START ";
    ref_hex(start+11,(const uint8_t*)&ref_header,sizeof(ref_header));
    if(psa_hash_setup(&ref_hash,PSA_ALG_SHA_256)!=PSA_SUCCESS||
       !ref_expect(start,"REF1 READY",15000)||!ref_live()){
        ref_cancel();
        return MSG("502 Bad Gateway","REF1 start failed");
    }
    ref_started=ref_part=now();
    return MSG("200 OK","ready");
}
static esp_err_t ref_chunk(httpd_req_t *r){
    char offset[16],expected[16];
    snprintf(expected,sizeof(expected),"%lu",(unsigned long)ref_written);
    if(httpd_req_get_hdr_value_str(r,"X-Offset",offset,sizeof(offset))!=ESP_OK||
       strcmp(offset,expected)||r->content_len>ref_header.size-ref_written||
       !read_part(r,block,sizeof(block))||ref_expired()||
       psa_hash_update(&ref_hash,block,r->content_len)!=PSA_SUCCESS){
        ref_cancel();return MSG("400 Bad Request","REF1 offset, size or timeout");
    }
    for(size_t i=0;i<r->content_len;){
        char cmd[1056],ack[32];
        size_t n=r->content_len-i;
        if(n>512)n=512;
        int prefix=snprintf(cmd,sizeof(cmd),"REF1 DATA %lu ",(unsigned long)ref_written);
        ref_hex(cmd+prefix,block+i,n);
        snprintf(ack,sizeof(ack),"REF1 OK %lu",(unsigned long)(ref_written+n));
        if(!ref_expect(cmd,ack,3000)||ref_expired()){
            ref_cancel();return MSG("502 Bad Gateway","REF1 write failed or ACK lost");
        }
        ref_written+=(uint32_t)n;
        ref_part=now();i+=n;
    }
    return MSG("200 OK","ok");
}
static esp_err_t ref_post(httpd_req_t *r){
    if(!local_origin(r))return MSG("403 Forbidden","origin denied");
    if(!auth(r)||!ref_live())return MSG("401 Unauthorized","login required");
    if(!safe_header(r)||!running_valid)return MSG("409 Conflict","busy or safety confirmation missing");
    if(phase==REF_UPLOAD){
        if(ref_expired()){ref_cancel();return MSG("408 Request Timeout","expired");}
        if(!strcmp(r->uri,"/api/ref/abort")&&!r->content_len){
            bool ack=ref_expect("REF1 ABORT","REF1 ABORTED",1500);
            ref_wait();
            return ack?MSG("200 OK","aborted"):MSG("502 Bad Gateway","verify REF1 status");
        }
        if(!strcmp(r->uri,"/api/ref/chunk"))return ref_chunk(r);
        if(!strcmp(r->uri,"/api/ref/finish")&&!r->content_len){
            uint8_t digest[32];size_t n=0;
            if(ref_written!=ref_header.size||psa_hash_finish(&ref_hash,digest,sizeof(digest),&n)!=PSA_SUCCESS||
               n!=32||!same(digest,ref_header.digest,32)||ref_expired()){
                ref_cancel();return MSG("400 Bad Request","REF1 digest or size mismatch");
            }
            return ref_commit(r,"REF1 FINISH");
        }
    }
    if(!busy()){
        if(!strcmp(r->uri,"/api/ref/start"))return ref_begin(r,false);
        if(!strcmp(r->uri,"/api/ref/rollback"))return ref_begin(r,true);
    }
    return MSG("409 Conflict","operation unavailable");
}
