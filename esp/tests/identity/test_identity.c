#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "identity.h"
#include "psa/crypto.h"
#include "mbedtls/pk.h"
#include "mbedtls/x509_crt.h"

struct nvs_fake {
    unsigned char scalar[32];
    size_t len;
    unsigned writes, commits;
};
esp_err_t nvs_get_blob(nvs_handle_t h,const char *name,void *out,size_t *len){
    assert(!strcmp(name,"tls_p256_v3"));
    if(!h->len)return ESP_ERR_NVS_NOT_FOUND;
    assert(*len>=h->len);
    memcpy(out,h->scalar,h->len);*len=h->len;
    return ESP_OK;
}
esp_err_t nvs_set_blob(nvs_handle_t h,const char *name,const void *data,size_t len){
    assert(!strcmp(name,"tls_p256_v3")&&len==sizeof(h->scalar));
    memcpy(h->scalar,data,len);h->len=len;h->writes++;
    return ESP_OK;
}
esp_err_t nvs_commit(nvs_handle_t h){h->commits++;return ESP_OK;}

int main(void){
    assert(psa_crypto_init()==PSA_SUCCESS);
    struct nvs_fake store={0};
    arm_addrs_t a={
        .factory_mdns="dummy-aabbcc.local",.mdns="dummy-aabbcc.local",
        .ip4="192.0.2.7",.ip6={"fe80::7","fd00::7","2001:db8:1::7","2001:db8:2::7","2001:db8:3::7"},
        .n6=5
    };
    for(int i=0;i<6;i++){
        if(i==2){memset(a.domain,'a',63);a.domain[63]='.';memset(a.domain+64,'b',63);}
        if(i==3){strcpy(a.domain,"arm.local");strcpy(a.mdns,a.domain);}
        if(i==4){a.ip4[0]=0;a.n6=1;}
        if(i==5){strcpy(a.ip4,"192.0.2.9");a.n6=0;}
        arm_identity_t out={0};
        int e=identity_create(&store,&a,&out);
        if(e!=ESP_OK){fprintf(stderr,"identity_create failed for case %d: %d\n",i,e);return 1;}
        assert(store.writes==1&&store.commits==1);
        assert(strlen((const char *)out.cert)+1==out.cert_len);
        assert(strlen((const char *)out.key)+1==out.key_len);
        mbedtls_pk_context key;mbedtls_pk_init(&key);
        mbedtls_x509_crt cert;mbedtls_x509_crt_init(&cert);
        assert(mbedtls_pk_parse_key(&key,out.key,out.key_len,NULL,0)==0);
        assert(mbedtls_x509_crt_parse(&cert,out.cert,out.cert_len)==0);
        assert(mbedtls_pk_check_pair(&cert.pk,&key)==0);
        mbedtls_x509_crt_free(&cert);mbedtls_pk_free(&key);
        printf("%s %s %zu %zu\n%s",out.spki,out.fingerprint,out.key_len,out.cert_len,out.cert);
        identity_free(&out);
        assert(!out.key&&!out.cert);
    }
    arm_identity_t bad={0};
    store.len=31;
    assert(identity_create(&store,&a,&bad)!=ESP_OK&&!bad.key&&!bad.cert);
    memset(store.scalar,0,sizeof(store.scalar));store.len=32;
    assert(identity_create(&store,&a,&bad)!=ESP_OK&&!bad.key&&!bad.cert);
    assert(store.writes==1&&store.commits==1);
    return 0;
}
