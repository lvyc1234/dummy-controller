#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include <sys/socket.h>
#include <netinet/tcp.h>
#include <unistd.h>
#include "lwip/inet.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_https_server.h"
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "esp_system.h"
#include "esp_netif.h"
#include "driver/uart.h"
#include "nvs_flash.h"
#include "psa/crypto.h"
#include "esp_mac.h"
#include "net_profile.h"
#include "identity.h"
#include "station.h"
#include "discovery.h"
#if !defined(PSA_WANT_ALG_PBKDF2_HMAC)
#error "PBKDF2 provider unavailable"
#endif
#include "commands.h"

typedef struct { uint8_t salt[16], hash[32]; } verifier_t;
#define COST 20000
extern const uint8_t html[] asm("_binary_index_html_start");

static httpd_handle_t server,redirector;
static arm_ports_t ports;
static int extra_http=-1,extra_https=-1;
static uint16_t local_port(httpd_req_t *r){
    struct sockaddr_storage addr={0};
    socklen_t len=sizeof(addr);
    if(getsockname(httpd_req_to_sockfd(r),(struct sockaddr*)&addr,&len)!=0)return 0;
    if(addr.ss_family==AF_INET6)return ntohs(((struct sockaddr_in6*)&addr)->sin6_port);
    if(addr.ss_family==AF_INET)return ntohs(((struct sockaddr_in*)&addr)->sin_port);
    return 0;
}
static nvs_handle_t settings;
typedef struct { verifier_t verifier; char name[65]; } account_t;
static account_t account;
static char cookie[96];
static int64_t expiry,blocked;
static int failures,owner=-1;
static uint32_t tx_lines,rx_bytes;
static volatile bool link_up, wifi_lost;
static esp_netif_t *netif;
static arm_profile_t profile;
static arm_addrs_t addresses;
static arm_identity_t identity;
static portMUX_TYPE addr_mux=portMUX_INITIALIZER_UNLOCKED;
static bool discovery_running;
static int64_t retry_discovery;
static bool pump_pending, control_active;
static int64_t candidate_since;
static arm_addrs_t candidate;
static arm_addrs_t served;
static bool served_valid;
static int64_t now(void){return esp_timer_get_time()/1000;}
static void current_addresses(arm_addrs_t *out){
    portENTER_CRITICAL(&addr_mux);*out=addresses;portEXIT_CRITICAL(&addr_mux);
}
static void wipe(void *p,size_t n){volatile unsigned char *b=p;while(n--)*b++=0;}
static bool same(const void *a,const void *b,size_t n){
    const unsigned char *x=a,*y=b;volatile unsigned char d=0;
    while(n--)d|=*x++ ^ *y++;
    return d==0;
}
static bool derive(const char *pass,const uint8_t *salt,uint8_t out[32]){
    psa_key_derivation_operation_t op=PSA_KEY_DERIVATION_OPERATION_INIT;
    bool ok=psa_key_derivation_setup(&op,PSA_ALG_PBKDF2_HMAC(PSA_ALG_SHA_256))==PSA_SUCCESS &&
        psa_key_derivation_input_integer(&op,PSA_KEY_DERIVATION_INPUT_COST,COST)==PSA_SUCCESS &&
        psa_key_derivation_input_bytes(&op,PSA_KEY_DERIVATION_INPUT_SALT,salt,16)==PSA_SUCCESS &&
        psa_key_derivation_input_bytes(&op,PSA_KEY_DERIVATION_INPUT_PASSWORD,(const uint8_t*)pass,strlen(pass))==PSA_SUCCESS &&
        psa_key_derivation_output_bytes(&op,out,32)==PSA_SUCCESS;
    psa_key_derivation_abort(&op);
    return ok;
}
static bool verify(const char *pass){
    uint8_t digest[32];
    bool ok=derive(pass,account.verifier.salt,digest)&&same(account.verifier.hash,digest,32);
    wipe(digest,32);
    return ok;
}
static void ref_cancel(void);
static bool field_ok(const char *s){
    return s && *s && strlen(s)<=64 && !strpbrk(s,"\r\n");
}
// Keep username and password verifier in one committed record. NULL keeps the password.
static bool update_account(const char *name,const char *pass){
    if(!field_ok(name)||(pass&&!field_ok(pass)))return false;
    account_t next={.verifier=account.verifier};
    strcpy(next.name,name);
    bool ok=true;
    if(pass){
        esp_fill_random(next.verifier.salt,16);
        ok=derive(pass,next.verifier.salt,next.verifier.hash);
    }
    ok=ok && nvs_set_blob(settings,"account_v2",&next,sizeof(next))==ESP_OK && nvs_commit(settings)==ESP_OK;
    if(ok){account=next;failures=0;blocked=0;}
    wipe(&next,sizeof(next));
    return ok;
}
static bool active(void){return cookie[0] && now()<expiry;}
static bool connected(void){return server && owner>=0 && httpd_ws_get_fd_info(server,owner)==HTTPD_WS_CLIENT_WEBSOCKET;}
static void end_session(void){
    ref_cancel();
    int old=owner;
    bool close_it=connected();
    owner=-1;
    __atomic_store_n(&control_active,false,__ATOMIC_RELEASE);
    wipe(cookie,sizeof(cookie));expiry=0;
    // Do not enqueue a pointer to a session slot that could be reused.
    if(close_it)shutdown(old,SHUT_RDWR);
}
static void issue(void){
    end_session();
    uint8_t rnd[32];esp_fill_random(rnd,32);
    strcpy(cookie,"__Host-arm=");
    for(int i=0;i<32;i++)snprintf(cookie+11+2*i,3,"%02x",rnd[i]);
    wipe(rnd,sizeof(rnd));
    expiry=now()+900000;
}
static bool auth(httpd_req_t *r){
    char value[256];
    if(!active()||httpd_req_get_hdr_value_str(r,"Cookie",value,sizeof(value))!=ESP_OK)return false;
    char *state=NULL;
    for(char *p=strtok_r(value,";",&state);p;p=strtok_r(NULL,";",&state)){
        while(*p==' ')++p;
        if(strlen(p)==strlen(cookie)&&same(p,cookie,strlen(cookie)))return true;
    }
    return false;
}
static bool local_origin(httpd_req_t *r){
    arm_addrs_t a;current_addresses(&a);
    uint16_t port=local_port(r);
    return (port==443||(extra_https>=0&&port==ports.https))&&net_request_origin_valid(r,&a,port);
}
static esp_err_t reply(httpd_req_t *r,const char *status,const char *type,const char *body){
    httpd_resp_set_status(r,status);
    httpd_resp_set_type(r,type);
    httpd_resp_set_hdr(r,"Cache-Control","no-store");
    httpd_resp_set_hdr(r,"X-Content-Type-Options","nosniff");
    httpd_resp_set_hdr(r,"X-Frame-Options","DENY");
    httpd_resp_set_hdr(r,"Content-Security-Policy","default-src 'self'; connect-src 'self' wss:; style-src 'unsafe-inline'; script-src 'unsafe-inline'; base-uri 'none'; frame-ancestors 'none'; form-action 'none'");
    return httpd_resp_sendstr(r,body);
}
#define MSG(status,msg) reply(r,status,"text/plain; charset=utf-8",msg)
#include "service.inc"
#include "ref_bridge.inc"
static esp_err_t home(httpd_req_t *r){ return reply(r,"200 OK","text/html; charset=utf-8",(const char*)html); }
static esp_err_t get_config(httpd_req_t *r){
    if(!auth(r))return MSG("401 Unauthorized","login required");
    char config[260];
    snprintf(config,sizeof(config),"{\"version\":\"arm-secure-2\",\"tcp\":{\"enable\":false},\"ws\":{\"enable\":true,\"port\":%u,\"path\":\"/ws\",\"tls\":true},\"mqtt\":{\"enable\":false},\"rx\":27,\"tx\":26,\"baud\":115200,\"idle\":900}",(unsigned)local_port(r));
    return reply(r,"200 OK","application/json",config);
}
static esp_err_t get_network(httpd_req_t *r){
    if(!auth(r))return MSG("401 Unauthorized","login required");
    arm_addrs_t a;current_addresses(&a);
    nvs_stats_t stats={0};
    int available=nvs_get_stats(NULL,&stats)==ESP_OK?(int)stats.available_entries:-1;
    char b[2304];
    int n=snprintf(b,sizeof(b),
        "{\"ip4\":\"%s\",\"mask4\":\"%s\",\"gateway4\":\"%s\",\"dns4\":\"%s\",\"ip6\":[",
        a.ip4,a.mask4,a.gateway4,a.dns4);
    if(n<0||(size_t)n>=sizeof(b))return MSG("500 Internal Server Error","response overflow");
    size_t at=(size_t)n;
    for(size_t i=0;i<a.n6&&i<ARM_V6_MAX;i++){
        n=snprintf(b+at,sizeof(b)-at,"%s\"%s\"",i?",":"",a.ip6[i]);
        if(n<0||(size_t)n>=sizeof(b)-at)return MSG("500 Internal Server Error","response overflow");
        at+=(size_t)n;
    }
    n=snprintf(b+at,sizeof(b)-at,
        "],\"mdns\":\"%s\",\"factoryMdns\":\"%s\",\"domain\":\"%s\",\"id\":\"%s\",\"discovery\":%s,"
        "\"trial\":%s,\"heapFree\":%lu,\"heapMin\":%lu,\"nvsAvailable\":%d,"
        "\"ports\":{\"http\":%u,\"https\":%u,\"httpOn\":%s,\"httpsOn\":%s,"
        "\"httpReady\":%s,\"httpsReady\":%s},"
        "\"fingerprint\":\"%s\",\"spki\":\"%s\",\"profile\":{"
        "\"ip4\":\"%s\",\"mask4\":\"%s\",\"gateway4\":\"%s\",\"dns4\":\"%s\","
        "\"ip6\":\"%s\",\"gateway6\":\"%s\",\"domain\":\"%s\"}}",
        a.mdns,a.factory_mdns,a.domain,a.id,discovery_ready()?"true":"false",
        phase==TRIAL?"true":"false",(unsigned long)esp_get_free_heap_size(),(unsigned long)esp_get_minimum_free_heap_size(),available,
        (unsigned)ports.http,(unsigned)ports.https,ports.http_on?"true":"false",ports.https_on?"true":"false",
        extra_http>=0?"true":"false",extra_https>=0?"true":"false",
        identity.fingerprint,identity.spki,
        profile.ip4,profile.mask4,profile.gateway4,profile.dns4,profile.ip6,profile.gateway6,profile.domain);
    if(n<0||(size_t)n>=sizeof(b)-at)return MSG("500 Internal Server Error","response overflow");
    return reply(r,"200 OK","application/json; charset=utf-8",b);
}
static esp_err_t get_cert(httpd_req_t *r){
    if(!auth(r))return MSG("401 Unauthorized","login required");
    if(!identity.cert||!identity.cert_len)return MSG("503 Service Unavailable","certificate unavailable");
    httpd_resp_set_type(r,"application/x-pem-file");
    httpd_resp_set_hdr(r,"Cache-Control","no-store");
    httpd_resp_set_hdr(r,"Content-Disposition","attachment; filename=robot-certificate.pem");
    return httpd_resp_send(r,(const char*)identity.cert,(ssize_t)identity.cert_len-1);
}
static void reboot_after_save(void *arg){
    (void)arg;vTaskDelay(pdMS_TO_TICKS(1800));esp_restart();
}
static esp_err_t save_network(httpd_req_t *r){
    if(!local_origin(r))return MSG("403 Forbidden","origin denied");
    if(!auth(r))return MSG("401 Unauthorized","login required");
    if(busy())return MSG("409 Conflict","maintenance");
    char ctype[64],body[360]={0};
    if(r->content_len>=sizeof(body)||r->content_len<6||
       httpd_req_get_hdr_value_str(r,"Content-Type",ctype,sizeof(ctype))!=ESP_OK||
       strncmp(ctype,"text/plain",10))return MSG("400 Bad Request","invalid format");
    size_t used=0;
    while(used<r->content_len){
        int n=httpd_req_recv(r,body+used,r->content_len-used);
        if(n<=0){wipe(body,sizeof(body));return ESP_FAIL;}
        used+=(size_t)n;
    }
    if(!strcmp(r->uri,"/ports")){
        arm_ports_t next_ports;
        if(!safe_header(r))return MSG("409 Conflict","confirm isolation");
        if(!ports_parse(body,used,&next_ports))return MSG("400 Bad Request","invalid ports");
        if(!memcmp(&ports,&next_ports,sizeof(ports))&&(!ports.http_on||extra_http>=0)&&
           (!ports.https_on||extra_https>=0))return MSG("200 OK","unchanged");
        if(ports_save(settings,&next_ports)!=ESP_OK)return MSG("500 Internal Server Error","port write failed");
    }else{
        arm_profile_t next;
        if(!net_profile_parse_body(body,used,&next)){wipe(body,sizeof(body));return MSG("400 Bad Request","invalid network profile");}
        wipe(body,sizeof(body));
        if(!memcmp(&next,&profile,sizeof(next)))return MSG("200 OK","unchanged");
        if(net_profile_save(settings,&next)!=ESP_OK)return MSG("500 Internal Server Error","network write failed");
    }
    change_at=now()+1800;phase=RESTARTING;
    end_session();
    httpd_resp_set_hdr(r,"Set-Cookie","__Host-arm=; Path=/; Secure; HttpOnly; SameSite=Strict; Max-Age=0");
    if(xTaskCreate(reboot_after_save,"net-reboot",2048,NULL,5,NULL)!=pdPASS){
        // The profile is committed. Restart synchronously if task allocation fails.
        vTaskDelay(pdMS_TO_TICKS(250));
        esp_restart();
    }
    return MSG("200 OK","saved; device restarting");
}
static esp_err_t post(httpd_req_t *r){
    if(!local_origin(r))return MSG("403 Forbidden","origin denied");
    bool login=!strcmp(r->uri,"/login");
    if(!login && !auth(r))return MSG("401 Unauthorized","login required");
    const char *clear="__Host-arm=; Path=/; Secure; HttpOnly; SameSite=Strict; Max-Age=0";
    if(!strcmp(r->uri,"/logout")){
        cancel_upload();end_session();
        httpd_resp_set_hdr(r,"Set-Cookie",clear);
        return MSG("200 OK","signed out");
    }
    if(busy()&&!(login&&(phase==TRIAL||phase==REF_WAIT)))return MSG("409 Conflict","maintenance");
    if(now()<blocked)return MSG("429 Too Many Requests","wait 60 seconds");
    bool edit=!strcmp(r->uri,"/account");
    char b[195]={0},ctype[64];
    if(!r->content_len||r->content_len>=sizeof(b)||
       httpd_req_get_hdr_value_str(r,"Content-Type",ctype,sizeof(ctype))!=ESP_OK ||
       strncmp(ctype,"text/plain",10))return MSG("400 Bad Request","text/plain");
    size_t p=0;
    while(p<r->content_len){
        int n=httpd_req_recv(r,b+p,r->content_len-p);
        if(n<=0){wipe(b,sizeof(b));return ESP_FAIL;}
        p+=n;
    }
    char *sep=strchr(b,'\n'),*third=NULL;
    if(strlen(b)!=p || !sep || strchr(b,'\r')){
        wipe(b,sizeof(b));return MSG("400 Bad Request","invalid format");
    }
    *sep++=0;
    if(edit){
        third=strchr(sep,'\n');
        if(third)*third++=0;
    }
    if(!field_ok(b)||!field_ok(sep)||(edit&&(!third||(*third&&!field_ok(third))))){
        wipe(b,sizeof(b));return MSG("400 Bad Request","invalid fields");
    }
    bool valid=login ? (verify(sep)&&!strcmp(b,account.name)) : verify(b);
    if(!valid){
        wipe(b,sizeof(b));
        if(++failures>=5){blocked=now()+60000; failures=0;}
        return MSG("401 Unauthorized","invalid credentials");
    }
    failures=0;
    if(!login){
        bool ok=edit?update_account(sep,*third?third:NULL):update_account(account.name,sep);
        wipe(b,sizeof(b));
        if(!ok)return MSG("500 Internal Server Error","account write failed");
        end_session();httpd_resp_set_hdr(r,"Set-Cookie",clear);
        return MSG("200 OK","changed");
    }
    wipe(b,sizeof(b));
    // Only a verified login can replace a controller. The old socket loses
    // authority immediately, even if its close notification cannot be delivered.
    if(connected()){
        uint8_t reason[]="\x0f\xa1" "replaced"; // private close code 4001
        httpd_ws_frame_t frame={.type=HTTPD_WS_TYPE_CLOSE,.payload=reason,.len=sizeof(reason)-1};
        httpd_ws_send_frame_async(server,owner,&frame);
    }
    resumable=false;issue();
    char field[155];
    snprintf(field,sizeof(field),"%s; Path=/; Secure; HttpOnly; SameSite=Strict",cookie);
    httpd_resp_set_hdr(r,"Set-Cookie",field);
    return MSG("200 OK","ok");
}
static esp_err_t pre_ws(httpd_req_t *r){
    if(!auth(r)){ MSG("401 Unauthorized","login required");return ESP_FAIL;}
    if(!local_origin(r)){MSG("403 Forbidden","origin denied");return ESP_FAIL;}
    if(connected()){MSG("409 Conflict","controller busy");return ESP_FAIL;}
    if(!ref_busy())uart_flush_input(UART_NUM_1);
    owner=httpd_req_to_sockfd(r);
    // WSS often sends a short header and a separate TLS payload. Do not hold
    // the second write until a delayed TCP acknowledgement arrives.
    const int one=1;
    if(setsockopt(owner,IPPROTO_TCP,TCP_NODELAY,&one,sizeof(one))<0)
        printf("WSS TCP_NODELAY unavailable\n");
    __atomic_store_n(&control_active,true,__ATOMIC_RELEASE);
    return ESP_OK;
}
static esp_err_t ws_text(httpd_req_t *r,const char *s){
    httpd_ws_frame_t f={.type=HTTPD_WS_TYPE_TEXT,.payload=(uint8_t*)s,.len=strlen(s)};
    return httpd_ws_send_frame(r,&f);
}
static esp_err_t on_ws(httpd_req_t *r){
    if(r->method==HTTP_GET)return MSG("400 Bad Request","WebSocket required");
    if(!active()||!link_up||wifi_lost||owner!=httpd_req_to_sockfd(r))return ESP_FAIL;
    char buf[J6_MAX_LINE+3]={0}; // frame + optional CRLF + NUL
    httpd_ws_frame_t f={.payload=(uint8_t *)buf};
    if(httpd_ws_recv_frame(r,&f,sizeof(buf)-1)!=ESP_OK || f.type!=HTTPD_WS_TYPE_TEXT ||
       !f.final || !f.len || f.len>=sizeof(buf) || strlen(buf)!=f.len)return ESP_FAIL;
    if(buf[f.len-1]=='\n')buf[--f.len]=0;
    if(f.len && buf[f.len-1]=='\r')buf[--f.len]=0;
    if(!strcmp(buf,"?ping"))return ws_text(r,"@pong");
    if(!strcmp(buf,"?status")){
        char msg[124];
        snprintf(msg,sizeof(msg),"@ready tx=%lu rx=%lu ttl=%lld heap=%lu",
            (unsigned long)tx_lines,(unsigned long)rx_bytes,(long long)((expiry-now())/1000),(unsigned long)esp_get_free_heap_size());
        return ws_text(r,msg);
    }
    if(!active() || !link_up || wifi_lost || f.len>J6_MAX_LINE || !command_allowed(buf,busy()))return ws_text(r,"@rejected");
    expiry=now()+900000;
    buf[f.len++]='\n';
    if(uart_write_bytes(UART_NUM_1,buf,f.len)!=(int)f.len)return ws_text(r,"@uart_error");
    buf[f.len-1]=0;
    tx_lines++;
    return ESP_OK;
}
static void pump(void *arg){
    (void)arg;
    __atomic_store_n(&pump_pending,false,__ATOMIC_RELEASE);
    service_poll();
    ref_poll();
    if(__atomic_exchange_n(&wifi_lost,false,__ATOMIC_ACQ_REL)||!link_up||!active()){if(cookie[0])end_session();}
    if(owner>=0 && !connected()){
        owner=-1;
        __atomic_store_n(&control_active,false,__ATOMIC_RELEASE);
    }
    if(ref_busy())return;
    uint8_t chunk[256];
    int n=uart_read_bytes(UART_NUM_1,chunk,sizeof(chunk),0);
    if(n<=0)return;
    rx_bytes+=n;
    if(owner<0||!active())return;
    for(int i=0;i<n;i++)if((chunk[i]<32&&chunk[i]!='\n'&&chunk[i]!='\r'&&chunk[i]!='\t')||chunk[i]>126)chunk[i]='?';
    httpd_ws_frame_t f={.type=HTTPD_WS_TYPE_TEXT,.payload=chunk,.len=(size_t)n};
    if(httpd_ws_send_frame_async(server,owner,&f)!=ESP_OK)end_session();
}
// An extra socket is owned by app_main until the corresponding httpd task
// has stopped. dual_listener.py puts it in that task's normal select loop.
static void keep_descriptor(void *ptr){(void)ptr;}
static void release_listener(int *fd){
    if(*fd>=0){close(*fd);*fd=-1;}
}
static int listen_extra(uint16_t port){
    int fd=socket(AF_INET6,SOCK_STREAM,IPPROTO_TCP);
    if(fd<0)return -1;
    int one=1,zero=0;
    struct sockaddr_in6 a={.sin6_family=AF_INET6,.sin6_port=htons(port),.sin6_addr=IN6ADDR_ANY_INIT};
    if(setsockopt(fd,IPPROTO_IPV6,IPV6_V6ONLY,&zero,sizeof(zero))||
       setsockopt(fd,SOL_SOCKET,SO_REUSEADDR,&one,sizeof(one))||
       bind(fd,(struct sockaddr*)&a,sizeof(a))||listen(fd,3)){
        close(fd);return -1;
    }
    return fd;
}
static esp_err_t redirect_http(httpd_req_t *r){
    char host[192],url[160];
    arm_addrs_t a;current_addresses(&a);
    uint16_t from=local_port(r);
    uint16_t to=(from!=80&&extra_https>=0)?ports.https:443;
    if((from!=80&&(extra_http<0||from!=ports.http))||
       httpd_req_get_hdr_value_str(r,"Host",host,sizeof(host))!=ESP_OK||
       !net_redirect(host,&a,from,to,url))return MSG("400 Bad Request","invalid device address");
    httpd_resp_set_status(r,"302 Found");
    httpd_resp_set_hdr(r,"Location",url);
    httpd_resp_set_hdr(r,"Cache-Control","no-store");
    httpd_resp_set_hdr(r,"Referrer-Policy","no-referrer");
    return httpd_resp_send(r,NULL,0);
}
static esp_err_t start_redirector(void){
    httpd_config_t cfg=HTTPD_DEFAULT_CONFIG();
    cfg.server_port=80;
    cfg.stack_size=6144;
    cfg.max_open_sockets=2;
    cfg.max_uri_handlers=2;
    cfg.max_resp_headers=6;
    cfg.recv_wait_timeout=cfg.send_wait_timeout=2;
    cfg.lru_purge_enable=true;
    cfg.uri_match_fn=httpd_uri_match_wildcard;
    cfg.global_user_ctx=&extra_http;
    cfg.global_user_ctx_free_fn=keep_descriptor;
    esp_err_t err=httpd_start(&redirector,&cfg);
    if(err!=ESP_OK){redirector=NULL;return err;}
    httpd_uri_t route={.uri="/*",.method=HTTP_GET,.handler=redirect_http};
    err=httpd_register_uri_handler(redirector,&route);
    route.method=HTTP_HEAD;
    if(err==ESP_OK)err=httpd_register_uri_handler(redirector,&route);
    if(err!=ESP_OK){ESP_ERROR_CHECK(httpd_stop(redirector));redirector=NULL;}
    return err;
}
static esp_err_t start_tls(void){
    httpd_ssl_config_t cfg=HTTPD_SSL_CONFIG_DEFAULT();
    cfg.servercert=identity.cert;cfg.servercert_len=identity.cert_len;
    cfg.prvtkey_pem=identity.key;cfg.prvtkey_len=identity.key_len;
    cfg.httpd.global_user_ctx=&extra_https;
    cfg.httpd.global_user_ctx_free_fn=keep_descriptor;
    cfg.httpd.stack_size=12288;
    cfg.httpd.max_open_sockets=4;
    cfg.httpd.max_uri_handlers=28;
    cfg.httpd.max_resp_headers=12;
    cfg.httpd.lru_purge_enable=true;
    cfg.httpd.recv_wait_timeout=4;
    cfg.httpd.send_wait_timeout=4;
    esp_err_t err=httpd_ssl_start(&server,&cfg);
    if(err!=ESP_OK){server=NULL;return err;}
    httpd_uri_t routes[]={
        {.uri="/",.method=HTTP_GET,.handler=home},
        {.uri="/login",.method=HTTP_POST,.handler=post},
        {.uri="/logout",.method=HTTP_POST,.handler=post},
        {.uri="/password",.method=HTTP_POST,.handler=post},
        {.uri="/account",.method=HTTP_POST,.handler=post},
        {.uri="/api/config/get",.method=HTTP_GET,.handler=get_config},
        {.uri="/api/network",.method=HTTP_GET,.handler=get_network},
        {.uri="/api/cert",.method=HTTP_GET,.handler=get_cert},
        {.uri="/ports",.method=HTTP_POST,.handler=save_network},
        {.uri="/network",.method=HTTP_POST,.handler=save_network},
        {.uri="/api/system",.method=HTTP_GET,.handler=service_info},
        {.uri="/api/resume",.method=HTTP_POST,.handler=service_post},
        {.uri="/api/ota/start",.method=HTTP_POST,.handler=service_post},
        {.uri="/api/ota/chunk",.method=HTTP_POST,.handler=service_post},
        {.uri="/api/ota/abort",.method=HTTP_POST,.handler=service_post},
        {.uri="/api/ota/finish",.method=HTTP_POST,.handler=service_post},
        {.uri="/api/ota/rollback",.method=HTTP_POST,.handler=service_post},
        {.uri="/api/ref",.method=HTTP_GET,.handler=ref_info},
        {.uri="/api/ref/start",.method=HTTP_POST,.handler=ref_post},
        {.uri="/api/ref/chunk",.method=HTTP_POST,.handler=ref_post},
        {.uri="/api/ref/finish",.method=HTTP_POST,.handler=ref_post},
        {.uri="/api/ref/abort",.method=HTTP_POST,.handler=ref_post},
        {.uri="/api/ref/rollback",.method=HTTP_POST,.handler=ref_post},
        {.uri="/api/wifi/try",.method=HTTP_POST,.handler=service_post},
        {.uri="/api/wifi/confirm",.method=HTTP_POST,.handler=service_post},
        {.uri="/api/wifi/cancel",.method=HTTP_POST,.handler=service_post},
        {.uri="/ws",.method=HTTP_GET,.handler=on_ws,.is_websocket=true,.ws_pre_handshake_cb=pre_ws}
    };
    for(unsigned i=0;i<sizeof(routes)/sizeof(routes[0]);++i){
        err=httpd_register_uri_handler(server,&routes[i]);
        if(err!=ESP_OK){httpd_ssl_stop(server);server=NULL;return err;}
    }
    printf("ARM DUAL HTTPS ready\nTLS certificate SHA256 %s\nTLS public key SPKI SHA256 %s\n",
           identity.fingerprint,identity.spki);
    return ESP_OK;
}
static esp_err_t start_server(void){
    if(ports.https_on)extra_https=listen_extra(ports.https);
    if(ports.http_on)extra_http=listen_extra(ports.http);
    esp_err_t err=start_tls();
    if(err==ESP_OK)err=start_redirector();
    if(err!=ESP_OK){
        if(server){ESP_ERROR_CHECK(httpd_ssl_stop(server));server=NULL;}
        release_listener(&extra_http);release_listener(&extra_https);
        return err;
    }
    printf("HTTP 80 + %d, HTTPS/WSS 443 + %d (0=off or unavailable)\n",
           extra_http>=0?ports.http:0,extra_https>=0?ports.https:0);
    return ESP_OK;
}
static void fill_identity_names(arm_addrs_t *a){
    uint8_t mac[6]={0};
    if(esp_read_mac(mac,ESP_MAC_WIFI_STA)!=ESP_OK)return;
    snprintf(a->id,sizeof(a->id),"%02x%02x%02x%02x%02x%02x",mac[0],mac[1],mac[2],mac[3],mac[4],mac[5]);
    snprintf(a->factory_mdns,sizeof(a->factory_mdns),"dummy-%02x%02x%02x.local",mac[3],mac[4],mac[5]);
    const size_t length=strlen(a->domain);
    // Profile validation restricts .local names to a single 1..63-byte label.
    bool custom=length>6 && length<sizeof(a->mdns) && !strcmp(a->domain+length-6,".local");
    strcpy(a->mdns,custom?a->domain:a->factory_mdns);
}
static bool stop_services(void){
    if(redirector){
        if(httpd_stop(redirector)!=ESP_OK)return false;
        redirector=NULL;
    }
    if(server){
        // The HTTP task owns the session state until it has actually stopped.
        esp_err_t e=httpd_ssl_stop(server);
        if(e!=ESP_OK){printf("HTTPS stop failed: %s\n",esp_err_to_name(e));return false;}
        server=NULL;
        cancel_upload();end_session();
        __atomic_store_n(&pump_pending,false,__ATOMIC_RELEASE);
    }
    release_listener(&extra_http);release_listener(&extra_https);
    if(discovery_running){discovery_stop();discovery_running=false;}
    identity_free(&identity);
    served_valid=false;
    return true;
}
static void advertise(const arm_addrs_t *a){
    esp_err_t e=discovery_start(netif,a);
    if(e==ESP_OK)discovery_running=true;
    else{
        printf("mDNS discovery start failed: %s\n",esp_err_to_name(e));
        retry_discovery=now()+15000;
    }
}
static bool has_address(const arm_addrs_t *a){return a->ip4[0]||a->n6;}
static bool same_addresses(const arm_addrs_t *a,const arm_addrs_t *b){
    // Only SANs affect the TLS identity. DNS and gateway changes are visible
    // immediately via /api/network without tearing down the HTTPS server.
    return !strcmp(a->ip4,b->ip4)&&a->n6==b->n6&&
        !memcmp(a->ip6,b->ip6,a->n6*sizeof(a->ip6[0]))&&
        !strcmp(a->factory_mdns,b->factory_mdns)&&!strcmp(a->domain,b->domain);
}
static void network_service_tick(void){
    arm_addrs_t next={0};
    if(!station_snapshot(&next))return;
    next.n6=next.n6>ARM_V6_MAX?ARM_V6_MAX:next.n6;
    strcpy(next.domain,profile.domain);
    fill_identity_names(&next);
    portENTER_CRITICAL(&addr_mux);addresses=next;portEXIT_CRITICAL(&addr_mux);
    if(!has_address(&next)){
        candidate_since=0;
        memset(&candidate,0,sizeof(candidate));
        if(server||identity.cert)stop_services();
        return;
    }
    if(!candidate_since||!same_addresses(&candidate,&next)){
        candidate=next;
        candidate_since=now();
        return;
    }
    if(now()-candidate_since<3000)return;
    if(server&&served_valid&&same_addresses(&served,&next)){
        if(!discovery_running&&now()>=retry_discovery)advertise(&next);
        return;
    }
    if(server&&(phase==UPLOAD||phase==RESTARTING||phase==SWITCHING||ref_busy()))return;
    if(server&&__atomic_load_n(&control_active,__ATOMIC_ACQUIRE))return;
    if((server||identity.cert)&&!stop_services())return;
    esp_err_t e=identity_create(settings,&next,&identity);
    if(e!=ESP_OK){printf("TLS identity create failed: %s\n",esp_err_to_name(e));candidate_since=now();return;}
    e=start_server();
    if(e!=ESP_OK){printf("HTTPS start failed: %s\n",esp_err_to_name(e));identity_free(&identity);candidate_since=now();return;}
    advertise(&next);
    served=next;served_valid=true;
}
static void event(void *a,esp_event_base_t base,int32_t id,void *eventdata){
    if(base==WIFI_EVENT && id==WIFI_EVENT_STA_START)esp_wifi_connect();
    if(base==WIFI_EVENT && id==WIFI_EVENT_STA_DISCONNECTED){
        __atomic_store_n(&wifi_lost,true,__ATOMIC_RELEASE);
        __atomic_store_n(&link_up,false,__ATOMIC_RELEASE);
        if(phase!=SWITCHING)esp_wifi_connect();
    }
    if(base==WIFI_EVENT && id==WIFI_EVENT_STA_CONNECTED){
        __atomic_store_n(&link_up,true,__ATOMIC_RELEASE);
    }
    if(base==IP_EVENT&&id==IP_EVENT_STA_GOT_IP){
        ip_event_got_ip_t *ev=eventdata;
        printf("ARM IP " IPSTR "\n",IP2STR(&ev->ip_info.ip));
        __atomic_store_n(&link_up,true,__ATOMIC_RELEASE);
    }
}
static void reset_serial(void *ptr){
    char *newpass=ptr;
    if(busy()){if(newpass){wipe(newpass,strlen(newpass));free(newpass);}return;}
    resumable=false;
    bool ok=newpass?update_account(account.name,newpass):update_account("admin","admin");
    if(ok)end_session();
    printf("%s: %s\n",newpass?"Local password update":"Local account reset",ok?"ok":"failed");
    if(newpass){wipe(newpass,strlen(newpass));free(newpass);}
}
static void maintenance(void){
    static char line[132];static size_t n;static bool bad;
    int c;
    for(int i=0;i<128&&(c=getchar())!=EOF;i++){
        if(c=='\r')continue;
        if(c!='\n'){
            if(n<sizeof(line)-1 && c>0 && c<256)line[n++]=c;else bad=true;
            continue;
        }
        line[n]=0;
        if((busy())&&strcmp(line,"network-info"))bad=true;
        if(!bad && !strcmp(line,"reset-account")){
            if(server){if(httpd_queue_work(server,reset_serial,NULL)!=ESP_OK)printf("Local account reset: busy\n");}
            else reset_serial(NULL);
        }else if(!bad&&!strcmp(line,"reset-network")){
            arm_profile_t defaults;net_profile_defaults(&defaults);
            if(ports_save(settings,&PORT_DEFAULTS)==ESP_OK&&net_profile_save(settings,&defaults)==ESP_OK){printf("Network profile reset; restarting\n");esp_restart();}
            else printf("Network profile reset failed\n");
        }else if(!bad&&!strcmp(line,"network-info")){
            arm_addrs_t a;current_addresses(&a);
            printf("HTTP 80 + %d, HTTPS/WSS 443 + %d (0=off or unavailable)\n",
                extra_http>=0?ports.http:0,extra_https>=0?ports.https:0);
            printf("IPv4 %s mask %s gateway %s DNS %s\n",a.ip4,a.mask4,a.gateway4,a.dns4);
            for(size_t i=0;i<a.n6;i++)printf("IPv6 %s\n",a.ip6[i]);
            printf("mDNS %s domain %s TLS SHA256 %s SPKI SHA256 %s\n",a.mdns,a.domain,
                   identity.fingerprint[0]?identity.fingerprint:"unavailable",
                   identity.spki[0]?identity.spki:"unavailable");
            nvs_stats_t stats={0};
            int available=nvs_get_stats(NULL,&stats)==ESP_OK?(int)stats.available_entries:-1;
            printf("Heap free %lu minimum %lu bytes, NVS available %d entries\n",
                (unsigned long)esp_get_free_heap_size(),(unsigned long)esp_get_minimum_free_heap_size(),available);
        }else if(!bad && !strncmp(line,"passwd ",7) && n>=8 && n<=71){
            char *s=strdup(line+7);
            if(s&&server){if(httpd_queue_work(server,reset_serial,s)!=ESP_OK){wipe(s,strlen(s));free(s);}}
            else if(s){reset_serial(s);}
        }else if(!bad && !strncmp(line,"wifi ",5)){
            char *ssid=line+5,*pw=strchr(ssid,' ');
            if(pw && pw>ssid && pw-ssid<=31 && strlen(pw+1)>=8 && strlen(pw+1)<=63){
                *pw++=0;
                wifi_record_t cfg={0};
                strcpy((char*)cfg.ssid,ssid);strcpy((char*)cfg.password,pw);
                if(save_wifi(&cfg))esp_restart();
                wipe(&cfg,sizeof(cfg));
            }
        }
        wipe(line,sizeof(line));bad=false;n=0;
    }
    clearerr(stdin);
}
void app_main(void){
    setvbuf(stdin,NULL,_IONBF,0);
    ESP_ERROR_CHECK(nvs_flash_init());
    ESP_ERROR_CHECK(psa_crypto_init()==PSA_SUCCESS?ESP_OK:ESP_FAIL);
    ESP_ERROR_CHECK(nvs_open("arm_secure",NVS_READWRITE,&settings));
    service_init();
    size_t sz=sizeof(account);
    esp_err_t ret=nvs_get_blob(settings,"account_v2",&account,&sz);
    if(ret==ESP_ERR_NVS_NOT_FOUND){
        memset(&account,0,sizeof(account));
        sz=sizeof(verifier_t);
        ret=nvs_get_blob(settings,"verifier",&account.verifier,&sz);
        if(ret==ESP_ERR_NVS_NOT_FOUND){
            if(phase==CHECKING)esp_restart();
            strcpy(account.name,"admin");
            if(!update_account("admin","admin")){printf("Initial account setup failed; stopped\n");return;}
        }else if(ret==ESP_OK&&sz==sizeof(verifier_t))strcpy(account.name,"lyc");
        else if(ret!=ESP_OK||sz!=sizeof(verifier_t)){if(phase==CHECKING)esp_restart();printf("Legacy auth read error; stopped\n");return;}
    }else if(ret!=ESP_OK||sz!=sizeof(account)||!memchr(account.name,0,sizeof(account.name))||!field_ok(account.name)){
        if(phase==CHECKING)esp_restart();
        printf("Auth settings error; stopped\n");return;
    }
    if(ports_load(settings,&ports)!=ESP_OK)printf("Invalid port settings; fixed ports only\n");
    ret=net_profile_load(settings,&profile);
    if(ret!=ESP_OK){
        if(phase==CHECKING)esp_restart();
        printf("Network settings error: %s; using DHCP/SLAAC. Use reset-network to repair.\n",esp_err_to_name(ret));
        net_profile_defaults(&profile);
    }
    const uart_config_t u={.baud_rate=115200,.data_bits=UART_DATA_8_BITS,.parity=UART_PARITY_DISABLE,
        .stop_bits=UART_STOP_BITS_1,.flow_ctrl=UART_HW_FLOWCTRL_DISABLE,.source_clk=UART_SCLK_DEFAULT};
    ESP_ERROR_CHECK(uart_param_config(UART_NUM_1,&u));
    ESP_ERROR_CHECK(uart_set_pin(UART_NUM_1,26,27,UART_PIN_NO_CHANGE,UART_PIN_NO_CHANGE));
    ESP_ERROR_CHECK(uart_driver_install(UART_NUM_1,2048,0,0,NULL,0));
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    netif=esp_netif_create_default_wifi_sta();
    ESP_ERROR_CHECK(station_init(netif,&profile));
    wifi_init_config_t w=WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&w));
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT,ESP_EVENT_ANY_ID,event,NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT,IP_EVENT_STA_GOT_IP,event,NULL));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));
    restore_wifi();
    wifi_config_t cfg={0};
    ESP_ERROR_CHECK(esp_wifi_get_config(WIFI_IF_STA,&cfg));
    printf("Network profile: %s\n",cfg.sta.ssid[0]?"present":"missing; use local wifi command");
    wipe(&cfg,sizeof(cfg));
    ESP_ERROR_CHECK(esp_wifi_start());
    wifi_ps_type_t normal_ps=WIFI_PS_MIN_MODEM;
    if(esp_wifi_get_ps(&normal_ps)!=ESP_OK)normal_ps=WIFI_PS_MIN_MODEM;
    bool low_latency=false;
    int64_t next_ps_try=0;
    printf("ARM DUAL IPv4 %s IPv6 %s. Existing accounts retained.\n",
           profile.ip4[0]?"static":"DHCP",profile.ip6[0]?"static":"SLAAC");
    int64_t next_network_check=0;
    for(;;){
        service_main();
        maintenance();
        // Only the radio policy changes. No extra UART commands or lease renewals.
        const bool want_low=__atomic_load_n(&control_active,__ATOMIC_ACQUIRE);
        if(want_low!=low_latency && now()>=next_ps_try){
            if(esp_wifi_set_ps(want_low?WIFI_PS_NONE:normal_ps)==ESP_OK)
                low_latency=want_low;
            else next_ps_try=now()+1000;
        }
        if(now()>=next_network_check){
            next_network_check=now()+500;
            network_service_tick();
            bool routable=served.ip4[0]!=0;
            for(size_t i=0;i<served.n6;i++)if(strncmp(served.ip6[i],"fe80:",5))routable=true;
            service_health(server&&redirector&&served_valid&&routable&&same_addresses(&served,&addresses));
        }
        // Don't let TLS handshakes or password verification build a queue
        // of stale serial polls. One pending poll is enough for fresh data.
        if(server&&!__atomic_exchange_n(&pump_pending,true,__ATOMIC_ACQ_REL)){
            if(httpd_queue_work(server,pump,NULL)!=ESP_OK)
                __atomic_store_n(&pump_pending,false,__ATOMIC_RELEASE);
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}
