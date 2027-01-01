// Host harness. Real package verification and service handlers; mocked board I/O.
#include <string.h>
#include <assert.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <setjmp.h>
#include "psa/crypto.h"
#define CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE 1
#define atomic_int int
#define atomic_uint unsigned
#define atomic_compare_exchange_strong(p,e,d) (*(p)==*(e)?(*(p)=(d),1):0)
#define ESP_OK 0
#define ESP_ERR_NVS_NOT_FOUND 1
#define ESP_FAIL -1
#define ESP_RST_SW 1
#define ESP_OTA_IMG_PENDING_VERIFY 1
#define ESP_OTA_IMG_VALID 2
#define ESP_OTA_IMG_ABORTED 3
#define ESP_OTA_IMG_INVALID 4
#define ESP_ERROR_CHECK(x) assert((x)==0)
#define pdPASS 1
#define xTaskCreate(...) 1
#define vTaskDelay(x) ((void)0)
#define vTaskDelete(x) return
#define esp_flash_get_physical_size(x,p) (*(p)=0x400000,0)
#define esp_random() 789
#define esp_reset_reason() 1
#define uart_is_driver_installed(x) true
#define uart_get_baudrate(x,y) (*(y)=115200,0)
#define field_ok(x) true
#define heap_caps_get_total_size(x) 200000
#define esp_get_free_heap_size() 100000
#define esp_get_minimum_free_heap_size() 50000
#define esp_wifi_set_config(...) 0
#define esp_wifi_start() 0
#define esp_wifi_stop() 0
#define WIFI_AUTH_WPA2_PSK 1
#define issue() (logged=true)
#define httpd_resp_set_hdr(...) 0
#define MSG(status,msg) atoi(status)
#define reply(...) 200
#define auth(r) logged
#define local_origin(r) origin
#define active() logged
#define wipe(p,n) memset(p,0,n)
#define same(a,b,n) !memcmp(a,b,n)
#define strtok_r strtok_s
#define esp_wifi_sta_get_ap_info(p) (memset(p,0,sizeof(*(p))),memcpy((p)->ssid,"test",4),0)
#define esp_ota_get_running_partition() (&a)
#define esp_ota_get_next_update_partition(x) (&b)
#define esp_ota_get_state_partition(p,s) (*(s)=(p)->state,0)
#define esp_ota_mark_app_valid_cancel_rollback() (a.state=2,0)
#define esp_ota_get_partition_description(p,d) (*(d)=desc,0)
#define esp_app_get_description() (&desc)
#define esp_partition_get_sha256(p,d) (memset(d,0x7f,32),0)
#define esp_ota_begin(p,n,h) (*(h)=1,used=0,0)
#define esp_ota_abort(h) (++aborts)
#define esp_ota_end(h) 0
#define esp_ota_set_boot_partition(p) (switches++,0)
#define esp_ota_write(h,d,n) (memcpy(flash+used,d,n),used+=(int)n,0)
#define esp_partition_read(p,i,d,n) (memcpy(d,flash+i,n),0)
typedef int esp_ota_handle_t,esp_err_t,esp_ota_img_states_t;
typedef struct {char version[32],project_name[32];} esp_app_desc_t;
typedef struct {uint32_t size;const char *label;int state;} esp_partition_t;
typedef struct {struct {char ssid[32],password[64];struct {int authmode;} threshold;}sta;}wifi_config_t;
typedef struct {char ssid[33];}wifi_ap_record_t;
typedef struct {const char *uri;size_t content_len;uint8_t *data;}httpd_req_t;
static esp_partition_t a={0x1e0000,"ota_0",2},b={0x1e0000,"ota_1",0};
static esp_app_desc_t desc={"4.0.0","dummy_secure"};
static uint8_t flash[0x1e0000],data[0x1e0000+160];
static bool origin=true,logged=true,safety=true,link_up=true,wifi_lost=false;
static int aborts,used,switches,settings,wifi_writes,offset;
static int64_t tm=0,expiry,candidate_since;
static int64_t now(void){return tm;}
static struct {int cert,key;}identity={1,1};
static char cookie[76];
static jmp_buf reset;
static void esp_restart(void){longjmp(reset,1);}
static bool stop_services(void){logged=false;return true;}
static int nvs_get_blob(int s,const char*k,void*d,size_t*n){
    if(!strcmp(k,"previous")){memset(d,0x7f,32);return 0;}
    return 1;
}
static int nvs_set_blob(int s,const char*k,const void*d,size_t n){
    if(!strcmp(k,"wifi_v4"))wifi_writes++;
    return 0;
}
static int nvs_erase_key(int s,const char*k){return 0;}
static int nvs_commit(int s){return 0;}
static int httpd_req_get_hdr_value_str(httpd_req_t*r,const char*k,char*d,size_t n){
    if(!strcmp(k,"X-Offset"))snprintf(d,n,"%d",offset);
    else if(!strcmp(k,"Cookie"))strcpy(d,cookie);
    else strcpy(d,safety?"isolated":"");
    return 0;
}
static int httpd_req_recv(httpd_req_t*r,char*d,size_t n){memcpy(d,r->data,n);return (int)n;}
#ifdef REF_TEST
#else
#endif
#include "service_host.inc"
static int post(const char*uri,void*p,size_t n){
    httpd_req_t r={uri,n,p};return service_post(&r);
}
#define start() post("/api/ota/start",data,160)
#define finish() post("/api/ota/finish",NULL,0)
#define chunk(i,n) (offset=(i),post("/api/ota/chunk",data+160+(i),n))
static void upload(void){
    assert(start()==200);
    for(int i=0;i<(int)manifest.size;i+=4096)
        assert(chunk(i,manifest.size-i>4096?4096:manifest.size-i)==200);
    assert(written==manifest.size);
}
int main(int argc,char**argv){
    assert(argc==2);
    FILE*f=fopen(argv[1],"rb");assert(f);
    size_t len=fread(data,1,sizeof(data),f);fclose(f);assert(len>65696);
    assert(psa_crypto_init()==PSA_SUCCESS);
    memset(cookie,'x',75);service_init();
    assert(phase==IDLE&&running_valid&&!previous[0]);
    logged=false;assert(start()==401);logged=true;
    safety=false;assert(start()==409);safety=true;
    origin=false;assert(start()==403);origin=true;
    for(int i=0;i<160;i++){
        data[i]^=1;assert(start()==400);data[i]^=1;
    }
    memcpy(desc.version,data+24,32);assert(start()==400);
    strcpy(desc.version,"9999.0.0");assert(start()==400);
    strcpy(desc.version,"4.0.0");assert(start()==200);
    assert(start()==409&&finish()==409);
    assert(chunk(0,4096)==200);tm+=20001;service_poll();
    assert(phase==IDLE&&aborts==1&&!switches);
    assert(start()==200);assert(chunk(0,4096)==200);
    wifi_lost=true;service_poll();wifi_lost=false;
    assert(phase==IDLE&&aborts==2&&!switches);
    assert(start()==200&&chunk(1,4096)==400);
    data[240]^=1;assert(start()==200&&chunk(0,4096)==400);data[240]^=1;
    upload();flash[777]^=1;assert(finish()==400&&!switches);
    upload();assert(finish()==200&&switches==1&&phase==RESTARTING);
    assert(start()==409);
    phase=CHECKING;a.state=1;running_valid=false;
    for(int i=0;i<24;i++){tm+=500;service_poll();service_health(false);}
    assert(!running_valid);
    for(int i=0;i<22;i++){tm+=500;service_poll();service_health(true);}
    assert(running_valid&&a.state==2&&phase==IDLE);
    assert(post("/api/ota/rollback",NULL,0)==409);
    b.state=2;assert(trustworthy_previous());
    assert(post("/api/ota/rollback",NULL,0)==200&&switches==2);
    phase=IDLE;
    assert(post("/api/wifi/try","test\nshort",10)==400);
    for(int i=0;i<2;i++){
        assert(post("/api/wifi/try","test\npassword",13)==200);
        assert(phase==SWITCHING&&!wifi_writes);
        tm+=1500;service_main();assert(phase==TRIAL&&!logged);
        link_up=true;assert(post("/api/wifi/confirm",NULL,0)==401);logged=true;
        assert(start()==409);
        if(!i){
            tm=trial_end;assert(post("/api/wifi/confirm",NULL,0)==409);
            if(!setjmp(reset)){guard_task(NULL);assert(0);}
            assert(!wifi_writes);phase=IDLE;
        }else assert(post("/api/wifi/confirm",NULL,0)==200&&wifi_writes==1&&phase==IDLE);
    }
    phase=CHECKING;tm=90001;
    if(!setjmp(reset)){guard_task(NULL);assert(0);}
    puts("PASS real PSA ECDSA, 160 modified headers, invalid versions, chunk order, timeout, disconnect, bad image, readback, valid switch, boot probation, rollback, trial timeout and confirmation.");
    return 0;
}
