#pragma once
#include "release_key.h"
typedef struct {
    char magic[8], model[16], version[32];
    uint32_t size, layout;
    uint8_t digest[32], signature[64];
} package_t;
_Static_assert(sizeof(package_t)==160,"Wire format");
static int64_t version_number(const char *p){
    int64_t v=0;
    for(int i=0;i<3;i++){
        int d=0,c=0;
        if(*p=='0'&&p[1]>='0'&&p[1]<='9')return -1;
        while(*p>='0'&&*p<='9'){
            if(++c>4)return -1;
            d=d*10+*p++-'0';
        }
        if(!c || *p++!=(i==2?0:'.'))return -1;
        v=v*10000+d;
    }
    return v;
}
static bool sha(const void *p,size_t len,uint8_t out[32]){
    size_t n=0;
    return psa_hash_compute(PSA_ALG_SHA_256,p,len,out,32,&n)==PSA_SUCCESS&&n==32;
}
static bool signed_manifest(const package_t *m,const char *current,uint32_t capacity){
    if(memcmp(m->magic,"DUMMYAB1",8)||memcmp(m->model,"DUMMY-V2-PICO-D4",16)||
       m->layout!=1||m->size<65536||m->size>capacity||m->version[31]||
       version_number(current)<0||version_number(m->version)<=version_number(current))return false;
    uint8_t h[32];
    psa_key_attributes_t a=PSA_KEY_ATTRIBUTES_INIT;
    mbedtls_svc_key_id_t k=MBEDTLS_SVC_KEY_ID_INIT;
    psa_set_key_type(&a,PSA_KEY_TYPE_ECC_PUBLIC_KEY(PSA_ECC_FAMILY_SECP_R1));
    psa_set_key_bits(&a,256);
    psa_set_key_usage_flags(&a,PSA_KEY_USAGE_VERIFY_HASH);
    psa_set_key_algorithm(&a,PSA_ALG_ECDSA(PSA_ALG_SHA_256));
    bool ok=sha(m,96,h)&&psa_import_key(&a,release_key,sizeof(release_key),&k)==PSA_SUCCESS&&
        psa_verify_hash(k,PSA_ALG_ECDSA(PSA_ALG_SHA_256),h,32,m->signature,64)==PSA_SUCCESS;
    psa_destroy_key(k);
    psa_reset_key_attributes(&a);
    return ok;
}
