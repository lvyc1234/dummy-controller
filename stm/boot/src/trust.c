#include "boot.h"
#include "release_key.h"
#include "uECC.h"
#include "tinycrypt/sha256.h"
#include <string.h>

static bool digest(const uint8_t *p, size_t n, uint8_t dst[32]) {
    struct tc_sha256_state_struct s;
    if (!tc_sha256_init(&s)) return false;
    while (n) {
        size_t take = n > 8192 ? 8192 : n;
        if (!tc_sha256_update(&s, p, take)) return false;
        p += take;
        n -= take;
        wdg_feed();
    }
    return tc_sha256_final(dst,&s) == 1;
}

static bool version_ok(const manifest_t *h) {
    uint32_t code=0;
    const char *s=h->version;
    for (unsigned i=0;i<3;i++) {
        uint32_t part=0;
        const char *start=s;
        while (*s>='0' && *s<='9') {
            if (s-start>=3) return false;
            part=part*10u+(uint32_t)(*s++-'0');
        }
        if (s==start || (s-start>1 && *start=='0')) return false;
        if (i<2 && *s++!='.') return false;
        code=code*1000u+part;
    }
    while (s<h->version+sizeof(h->version)) if (*s++!='\0') return false;
    return code!=0 && code==h->code;
}

bool header_valid(const manifest_t *h, unsigned slot) {
    static const char board[16]="DUMMY-F405RG", zero[8]={0};
    uint8_t hash[32];
    if (slot>1 || h->base!=APP_BASE(slot) || h->size<4096 || h->size>APP_SIZE ||
        h->flags || memcmp(h->magic,"DMYREF01",8) || memcmp(h->board,board,16) ||
        memcmp(h->reserved,zero,8) || !version_ok(h)) return false;
    return digest((const uint8_t*)h,96,hash) &&
        uECC_verify(ref_release_key,hash,sizeof hash,h->signature,uECC_secp256r1())==1;
}

bool image_valid(const manifest_t *h, unsigned slot) {
    if (!header_valid(h,slot)) return false;
    const uint8_t *image=flash_read(h->base);
    uint32_t v[2];
    memcpy(v,image,sizeof v);
    if (v[0]<=0x20000000u || v[0]>0x20020000u || (v[0]&7u) || !(v[1]&1u) ||
        (v[1]&~1u)<h->base+0x188u || (v[1]&~1u)>=h->base+h->size)
        return false;
    uint8_t hash[32];
    if (!digest(image,h->size,hash) || memcmp(h->digest,hash,sizeof hash)) return false;
    const size_t n=strlen(h->version)+1;
    unsigned markers=0;
    for (size_t i=0;i+9<=h->size;i++) {
        if (image[i]=='D' && !memcmp(image+i,"DMYREF01:",9)) {
            if (++markers>1 || i+9+n>h->size || memcmp(image+i+9,h->version,n)) return false;
        }
    }
    return markers==1;
}
