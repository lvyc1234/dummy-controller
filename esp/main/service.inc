// Included once by main.c. HTTP handlers and pump run on the same server task.
// Only the main task stops the server, switches networks or restarts the chip.
#include "esp_ota_ops.h"
#include "esp_app_desc.h"
#include "esp_flash.h"
#include "esp_heap_caps.h"
#include "package.h"
#include <stdatomic.h>
#ifndef CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE
#error Rollback bootloader required
#endif
enum { IDLE, CHECKING, UPLOAD, RESTARTING, SWITCHING, TRIAL, COMMITTING, REF_UPLOAD, REF_WAIT };
static atomic_int phase;
static atomic_uint pump_beat;
static uint32_t boot_id,flash_size;
static int64_t change_at,trial_end,healthy_since;
static const esp_partition_t *running,*other;
static bool running_valid;
static package_t manifest;
static esp_ota_handle_t handle;
static uint32_t written;
static int64_t last_part,started;
static uint8_t block[4096];
static uint8_t ticket[32];
static bool resumable;
static bool rolled_back;
static char previous[32];
typedef struct {uint8_t ssid[32],password[64];} wifi_record_t;
static wifi_record_t trial;
static bool busy(void){return phase!=IDLE;}
static bool valid_slot(const esp_partition_t *p){
    esp_ota_img_states_t s;
    return p&&esp_ota_get_state_partition(p,&s)==ESP_OK&&s==ESP_OTA_IMG_VALID;
}
static bool trustworthy_previous(void){
    uint8_t saved[32],actual[32];
    size_t n=sizeof(saved);
    esp_app_desc_t d;
    if(!valid_slot(other)||nvs_get_blob(settings,"previous",&saved,&n)!=ESP_OK||n!=32||
       esp_ota_get_partition_description(other,&d)!=ESP_OK||
       memcmp(d.project_name,esp_app_get_description()->project_name,sizeof(d.project_name))||
       d.version[31]||version_number(d.version)<0||
       esp_partition_get_sha256(other,actual)!=ESP_OK||!same(saved,actual,32))return false;
    strcpy(previous,d.version);
    return true;
}
static void cancel_upload(void){
    if(phase!=UPLOAD)return;
    if(handle)esp_ota_abort(handle);
    handle=0;written=0;phase=IDLE;
}
static bool expired_upload(void){
    return !active()||!link_up||wifi_lost||now()-last_part>=20000||now()-started>=600000;
}
static void service_poll(void){
    pump_beat++;
    if(phase==UPLOAD&&expired_upload())cancel_upload();
}
static void guard_task(void *unused){
    for(;;){
        vTaskDelay(pdMS_TO_TICKS(250));
        if(phase==CHECKING&&now()>=90000)esp_restart(); // pending boot -> rollback
        if(phase==TRIAL&&now()>=trial_end){
            int expected=TRIAL;
            if(atomic_compare_exchange_strong(&phase,&expected,RESTARTING))esp_restart();
        }
        if(phase==IDLE)break;
    }
    vTaskDelete(NULL);
}
static void service_init(void){
    running=esp_ota_get_running_partition();
    other=esp_ota_get_next_update_partition(NULL);
    ESP_ERROR_CHECK(esp_flash_get_physical_size(NULL,&flash_size));
    ESP_ERROR_CHECK(running&&other&&other!=running&&running->size==0x1e0000&&
        other->size==running->size&&flash_size>=0x400000?ESP_OK:ESP_FAIL);
    running_valid=valid_slot(running);
    esp_ota_img_states_t state;
    ESP_ERROR_CHECK(esp_ota_get_state_partition(running,&state));
    if(state==ESP_OTA_IMG_PENDING_VERIFY){
        phase=CHECKING;
        ESP_ERROR_CHECK(xTaskCreate(guard_task,"verify",3072,NULL,6,NULL)==pdPASS?ESP_OK:ESP_FAIL);
    }
    boot_id=esp_random();
    esp_ota_img_states_t alt;
    rolled_back=esp_ota_get_state_partition(other,&alt)==ESP_OK&&
        (alt==ESP_OTA_IMG_ABORTED||alt==ESP_OTA_IMG_INVALID);
    // Retain the digest through probation so a software rollback can resume too.
    size_t n=sizeof(ticket);
    if(nvs_get_blob(settings,"resume",&ticket,&n)==ESP_OK){
        bool allow=n==32&&esp_reset_reason()==ESP_RST_SW;
        if(!allow||phase!=CHECKING){
            bool erased=nvs_erase_key(settings,"resume")==ESP_OK&&nvs_commit(settings)==ESP_OK;
            resumable=allow&&erased;
        }else resumable=true;
    }
    if(phase==CHECKING){
        size_t key_len=0;
        ESP_ERROR_CHECK(nvs_get_blob(settings,"tls_p256_v3",NULL,&key_len));
        ESP_ERROR_CHECK(key_len==32?ESP_OK:ESP_FAIL);
    }
    trustworthy_previous();
}
static void service_health(bool online){
    static unsigned last;
    if(phase!=CHECKING)return;
    unsigned beat=pump_beat;
    uint32_t baud=0;
    if(!online||!link_up||wifi_lost||beat==last||!uart_is_driver_installed(UART_NUM_1)||
        uart_get_baudrate(UART_NUM_1,&baud)!=ESP_OK||baud<114000||baud>116400||
        !identity.cert||!identity.key||!field_ok(account.name)){
        healthy_since=0;
    }else if(!healthy_since)healthy_since=now();
    else if(now()-healthy_since>=10000){
        if(resumable){
            ESP_ERROR_CHECK(nvs_erase_key(settings,"resume"));
            ESP_ERROR_CHECK(nvs_commit(settings));
        }
        ESP_ERROR_CHECK(esp_ota_mark_app_valid_cancel_rollback());
        ESP_ERROR_CHECK(valid_slot(running)?ESP_OK:ESP_FAIL);
        running_valid=true;phase=IDLE;
    }
    last=beat;
}
static bool save_wifi(const wifi_record_t *a){
    return nvs_set_blob(settings,"wifi_v4",a,sizeof(*a))==ESP_OK&&nvs_commit(settings)==ESP_OK;
}
static void apply_wifi(const wifi_record_t *a){
    wifi_config_t cfg={0};
    memcpy(cfg.sta.ssid,a->ssid,32);
    memcpy(cfg.sta.password,a->password,64);
    cfg.sta.threshold.authmode=WIFI_AUTH_WPA2_PSK;
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA,&cfg));
    wipe(&cfg,sizeof(cfg));
}
static void restore_wifi(void){
    wifi_record_t a={0};size_t n=sizeof(a);
    esp_err_t e=nvs_get_blob(settings,"wifi_v4",&a,&n);
    if(e==ESP_OK&&n==sizeof(a)&&a.ssid[0]&&a.password[63]==0)apply_wifi(&a);
    else if(e!=ESP_ERR_NVS_NOT_FOUND&&phase==CHECKING)esp_restart();
    wipe(&a,sizeof(a));
}
static bool stop_services(void);
static void service_main(void){
    if(phase==RESTARTING&&now()>=change_at)esp_restart();
    if(phase!=SWITCHING||now()<change_at)return;
    if(!stop_services()||esp_wifi_stop()!=ESP_OK)esp_restart();
    link_up=false;wifi_lost=false;candidate_since=0;
    apply_wifi(&trial);
    phase=TRIAL;
    ESP_ERROR_CHECK(xTaskCreate(guard_task,"trial",3072,NULL,6,NULL)==pdPASS?ESP_OK:ESP_FAIL);
    ESP_ERROR_CHECK(esp_wifi_start());
}
static esp_err_t service_info(httpd_req_t *r){
    if(!auth(r))return MSG("401 Unauthorized","login required");
    char b[512];
    int state=phase;
    int seconds=state==TRIAL?(int)((trial_end-now()+999)/1000):0;
    snprintf(b,sizeof(b),"{\"model\":\"DUMMY-V2-PICO-D4\",\"version\":\"%s\",\"slot\":\"%s\","
        "\"boot\":%lu,\"valid\":%s,\"previous\":\"%s\",\"flash\":%lu,\"capacity\":%lu,"
        "\"heap\":%lu,\"free\":%lu,\"minimum\":%lu,\"trial\":%d,\"rolledBack\":%s,\"state\":\"%s\"}",
        esp_app_get_description()->version,running->label,(unsigned long)boot_id,
        state!=CHECKING&&running_valid?"true":"false",previous,(unsigned long)flash_size,
        (unsigned long)other->size,(unsigned long)heap_caps_get_total_size(MALLOC_CAP_8BIT),
        (unsigned long)esp_get_free_heap_size(),(unsigned long)esp_get_minimum_free_heap_size(),
        seconds>0?seconds:0,rolled_back?"true":"false",state==TRIAL?"trial":state==CHECKING?"checking":
        state==UPLOAD?"upload":state==REF_UPLOAD?"ref-upload":state==REF_WAIT?"ref-checking":state==IDLE?"idle":"restart");
    return reply(r,"200 OK","application/json",b);
}
static bool read_part(httpd_req_t *r,void *out,size_t max){
    if(!r->content_len||r->content_len>max)return false;
    int64_t limit=now()+12000;
    for(size_t i=0;i<r->content_len;){
        int n=httpd_req_recv(r,(char*)out+i,r->content_len-i);
        if(n<=0||now()>limit)return false;
        i+=n;
    }
    return true;
}
static bool safe_header(httpd_req_t *r){
    char h[16];
    return httpd_req_get_hdr_value_str(r,"X-Arm-Safe",h,sizeof(h))==ESP_OK&&!strcmp(h,"isolated");
}
static esp_err_t resume_session(httpd_req_t *r){
    if(phase==CHECKING)return MSG("503 Service Unavailable","checking");
    if(!resumable||busy()||active()||now()>180000)return MSG("401 Unauthorized","login required");
    char value[256];uint8_t h[32];
    if(httpd_req_get_hdr_value_str(r,"Cookie",value,sizeof(value))!=ESP_OK)return MSG("401 Unauthorized","login required");
    char *state=NULL;
    for(char *p=strtok_r(value,";",&state);p;p=strtok_r(NULL,";",&state)){
        while(*p==' ')p++;
        if(strlen(p)==75&&sha(p,75,h)&&same(h,ticket,32)){
            resumable=false;wipe(ticket,32);issue();
            char field[155];
            snprintf(field,sizeof(field),"%s; Path=/; Secure; HttpOnly; SameSite=Strict",cookie);
            httpd_resp_set_hdr(r,"Set-Cookie",field);
            return MSG("200 OK","ok");
        }
    }
    return MSG("401 Unauthorized","login required");
}
static esp_err_t change_boot(httpd_req_t *r){
    uint8_t h[32],current[32];
    if(!active()||!link_up||wifi_lost||!sha(cookie,strlen(cookie),h)||
       esp_partition_get_sha256(running,current)!=ESP_OK||
       nvs_set_blob(settings,"previous",current,32)!=ESP_OK||
       nvs_set_blob(settings,"resume",h,32)!=ESP_OK||nvs_commit(settings)!=ESP_OK||
       !link_up||wifi_lost||esp_ota_set_boot_partition(other)!=ESP_OK){
        nvs_erase_key(settings,"resume");nvs_commit(settings);
        previous[0]=0;cancel_upload();
        return MSG("500 Internal Server Error","cannot schedule boot");
    }
    change_at=now()+1800;phase=RESTARTING;
    return MSG("200 OK","restarting");
}
static esp_err_t ota_part(httpd_req_t *r){
    char seq[16],want[16];
    snprintf(want,sizeof(want),"%lu",(unsigned long)written);
    if(httpd_req_get_hdr_value_str(r,"X-Offset",seq,sizeof(seq))!=ESP_OK||strcmp(seq,want)||
       r->content_len>manifest.size-written||!read_part(r,block,sizeof(block))||expired_upload()){
        cancel_upload();return MSG("400 Bad Request","offset or timeout");
    }
    if(!written){
        if(r->content_len<288||block[0]!=0xe9||block[12]||block[13]||block[23]!=1||
           memcmp(block+32,"\x32\x54\xcd\xab",4)||memcmp(block+48,manifest.version,32)||
           memcmp(block+80,esp_app_get_description()->project_name,32)){
            cancel_upload();return MSG("400 Bad Request","wrong image");
        }
        esp_err_t e=nvs_erase_key(settings,"previous");
        if((e!=ESP_OK&&e!=ESP_ERR_NVS_NOT_FOUND)||nvs_commit(settings)!=ESP_OK){
            cancel_upload();return MSG("500 Internal Server Error","NVS unavailable");
        }
        previous[0]=0;
        if(esp_ota_begin(other,OTA_WITH_SEQUENTIAL_WRITES,&handle)!=ESP_OK){
            cancel_upload();return MSG("500 Internal Server Error","cannot start");
        }
    }
    if(esp_ota_write(handle,block,r->content_len)!=ESP_OK){
        cancel_upload();return MSG("500 Internal Server Error","write failed");
    }
    written+=r->content_len;last_part=now();
    return MSG("200 OK","ok");
}
static bool readback(void){
    psa_hash_operation_t op=PSA_HASH_OPERATION_INIT;
    uint8_t digest[32];size_t n=0;
    bool ok=psa_hash_setup(&op,PSA_ALG_SHA_256)==PSA_SUCCESS;
    for(uint32_t i=0;ok&&i<written;){
        size_t len=written-i>sizeof(block)?sizeof(block):written-i;
        ok=esp_partition_read(other,i,block,len)==ESP_OK&&psa_hash_update(&op,block,len)==PSA_SUCCESS;
        i+=len;
    }
    ok=ok&&psa_hash_finish(&op,digest,32,&n)==PSA_SUCCESS&&n==32&&same(digest,manifest.digest,32);
    psa_hash_abort(&op);
    return ok;
}
static esp_err_t service_post(httpd_req_t *r){
    if(!local_origin(r))return MSG("403 Forbidden","origin denied");
    const char *path=r->uri;
    if(!strcmp(path,"/api/resume"))return resume_session(r);
    if(!auth(r)||!link_up||wifi_lost)return MSG("401 Unauthorized","login required");
    if(phase==TRIAL&&!strcmp(path,"/api/wifi/confirm")){
        wifi_ap_record_t ap;
        int expected=TRIAL;
        if(now()>=trial_end||esp_wifi_sta_get_ap_info(&ap)!=ESP_OK||strncmp((const char*)ap.ssid,(const char*)trial.ssid,32)||
           now()>=trial_end||!atomic_compare_exchange_strong(&phase,&expected,COMMITTING))
            return MSG("409 Conflict","trial expired");
        if(!save_wifi(&trial))esp_restart();
        wipe(&trial,sizeof(trial));phase=IDLE;
        return MSG("200 OK","confirmed");
    }
    if(phase==TRIAL&&!strcmp(path,"/api/wifi/cancel")){
        change_at=now()+1200;phase=RESTARTING;
        return MSG("200 OK","reverting");
    }
    if(phase==UPLOAD){
        if(expired_upload()){cancel_upload();return MSG("408 Request Timeout","expired");}
        if(!strcmp(path,"/api/ota/abort")){cancel_upload();return MSG("200 OK","aborted");}
        if(!strcmp(path,"/api/ota/chunk"))return ota_part(r);
        if(!strcmp(path,"/api/ota/finish")&&written==manifest.size&&handle&&safe_header(r)){
            esp_err_t e=esp_ota_end(handle);handle=0;
            if(e!=ESP_OK||!readback()||expired_upload()){
                cancel_upload();return MSG("400 Bad Request","verification failed");
            }
            return change_boot(r);
        }
    }
    if(busy()||!running_valid||!safe_header(r))return MSG("409 Conflict","busy or safety confirmation missing");
    if(!strcmp(path,"/api/wifi/try")){
        char b[97]={0};
        bool ok=read_part(r,b,96)&&strlen(b)==r->content_len&&!strchr(b,'\r');
        char *p=ok?strchr(b,'\n'):NULL;
        if(!p||p==b||p-b>32||strlen(p+1)<8||strlen(p+1)>63||strchr(p+1,'\n')){
            wipe(b,sizeof(b));return MSG("400 Bad Request","invalid Wi-Fi");
        }
        memset(&trial,0,sizeof(trial));
        memcpy(trial.ssid,b,p-b);memcpy(trial.password,p+1,strlen(p+1));wipe(b,sizeof(b));
        trial_end=now()+180000;change_at=now()+1300;phase=SWITCHING;
        return MSG("200 OK","switching");
    }
    if(!strcmp(path,"/api/ota/start")){
        if(r->content_len!=sizeof(manifest)||!read_part(r,&manifest,sizeof(manifest))||
            !signed_manifest(&manifest,esp_app_get_description()->version,other->size))
            return MSG("400 Bad Request","invalid signature, model, size or version");
        written=0;started=last_part=now();expiry=now()+900000;phase=UPLOAD;
        return MSG("200 OK","ready");
    }
    if(!strcmp(path,"/api/ota/rollback")&&previous[0]&&trustworthy_previous())return change_boot(r);
    return MSG("409 Conflict","operation unavailable");
}
