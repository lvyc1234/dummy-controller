#pragma once
#include "ref_release_key.h"

// The ESP32 only ever sees the inactive-slot part of a dual package. The
// bootloader checks it independently, including a readback of all flash bytes.
enum { REF_A=0x08020000, REF_B=0x08080000, REF_MAX_SIZE=392704 };
typedef struct {
    char magic[8],board[16],version[16];
    uint32_t base,size,code,flags;
    uint8_t digest[32],reserved[8],signature[64];
} ref_header_t;
_Static_assert(sizeof(ref_header_t)==160,"REF1 header");
typedef struct {
    char slot,version[16],previous[16],state[12];
    unsigned reason;
} ref_status_t;

static int ref_version(const char *s) {
    int code=0;
    for(int i=0;i<3;i++) {
        if(*s=='0'&&s[1]>='0'&&s[1]<='9')return -1;
        int n=0;
        const char *p=s;
        while(*s>='0'&&*s<='9') {
            if(s-p==3)return -1;
            n=10*n+*s++-'0';
        }
        if(s==p||*s++!=(i==2?0:'.'))return -1;
        code=code*1000+n;
    }
    return code;
}
static bool ref_status(const char *line,ref_status_t *out) {
    if(strncmp(line,"REF1 ",5)||strlen(line)>64)return false;
    char copy[65];
    strcpy(copy,line+5);
    char *part[5]={copy};
    for(int i=1;i<5;i++) {
        char *p=strchr(part[i-1],' ');
        if(!p)return false;
        *p=0;part[i]=p+1;
    }
    const char *s=part[3];
    int version=ref_version(part[1]);
    if((strcmp(part[0],"A")&&strcmp(part[0],"B"))||version<0||
       (strcmp(part[2],"-")&&ref_version(part[2])<=0)||
       (strcmp(s,"boot")&&strcmp(s,"idle")&&strcmp(s,"recovery")&&strcmp(s,"upload")&&strcmp(s,"checking"))||
       (!version&&strcmp(s,"recovery")&&strcmp(s,"upload"))||
       (*part[4]<'0'||*part[4]>'2'||part[4][1]))return false;
    out->slot=*part[0];out->reason=(unsigned)(*part[4]-'0');
    strcpy(out->version,part[1]);
    strcpy(out->previous,*part[2]=='-'?"":part[2]);
    strcpy(out->state,s);
    return true;
}
static bool ref_signature(const ref_header_t *m) {
    if(memcmp(m->magic,"DMYREF01",8)||memcmp(m->board,"DUMMY-F405RG\0\0\0",16)||
       m->version[15]||!m->code||ref_version(m->version)!=(int)m->code||m->code>999999999u||
       m->size<4096||m->size>REF_MAX_SIZE||m->flags||(m->base!=REF_A&&m->base!=REF_B))return false;
    for(size_t i=strlen(m->version)+1;i<sizeof(m->version);++i)if(m->version[i])return false;
    for(size_t i=0;i<sizeof(m->reserved);++i)if(m->reserved[i])return false;
    uint8_t key[65]={4},hash[32];
    memcpy(key+1,ref_release_key,64);
    psa_key_attributes_t attrs=PSA_KEY_ATTRIBUTES_INIT;
    mbedtls_svc_key_id_t id=MBEDTLS_SVC_KEY_ID_INIT;
    psa_set_key_type(&attrs,PSA_KEY_TYPE_ECC_PUBLIC_KEY(PSA_ECC_FAMILY_SECP_R1));
    psa_set_key_bits(&attrs,256);
    psa_set_key_usage_flags(&attrs,PSA_KEY_USAGE_VERIFY_HASH);
    psa_set_key_algorithm(&attrs,PSA_ALG_ECDSA(PSA_ALG_SHA_256));
    bool ok=sha(m,96,hash)&&psa_import_key(&attrs,key,sizeof(key),&id)==PSA_SUCCESS&&
        psa_verify_hash(id,PSA_ALG_ECDSA(PSA_ALG_SHA_256),hash,32,m->signature,64)==PSA_SUCCESS;
    psa_destroy_key(id);
    psa_reset_key_attributes(&attrs);
    return ok;
}
static bool ref_newer(const ref_header_t *h,const ref_status_t *s) {
    return h->base==(s->slot=='A'?REF_B:REF_A)&&ref_version(s->version)<(int)h->code;
}
static bool ref_loader(const ref_status_t *s) {
    return !strcmp(s->state,"boot")||!strcmp(s->state,"recovery");
}
static bool ref_idle(const ref_status_t *s) {
    return !strcmp(s->state,"idle")&&ref_version(s->version)>0;
}
static void ref_hex(char *dst,const uint8_t *data,size_t size) {
    static const char hex[]="0123456789abcdef";
    for(size_t i=0;i<size;i++){
        *dst++=hex[data[i]>>4];*dst++=hex[data[i]&15];
    }
    *dst=0;
}
