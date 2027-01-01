#include "boot.h"
#include <string.h>

/* Standard CRC-32 on the journal only. Images always use public-key verification. */
uint32_t journal_crc(const void *bytes,size_t n) {
    const uint8_t *p=bytes;
    uint32_t crc=UINT32_MAX;
    while (n--) {
        crc^=*p++;
        for (unsigned i=0;i<8;i++) crc=(crc>>1)^((crc&1u)?0xedb88320u:0u);
    }
    return ~crc;
}

static bool consistent(const record_t *r) {
    static const uint8_t zero[24]={0};
    if (r->commit!=LOG_COMMIT || memcmp(r->magic,"DRJ1",4) ||
        r->seq==0 || r->state>TRYING || r->reason>MANUAL_ROLLBACK || r->active>1 ||
        r->version>999999999 || r->previous>999999999 ||
        memcmp(r->reserved,zero,sizeof zero) || r->crc!=journal_crc(r,56)) return false;
    if (r->alt==SLOT_NONE) return !r->previous && r->state==CONFIRMED;
    return r->alt==(r->active^1u) && r->previous && r->previous!=r->version;
}

bool journal_load(boot_t *b) {
    b->latest=0;
    for (uint32_t a=LOG_A;a<LOG_END;a+=sizeof(record_t)) {
        record_t r;
        memcpy(&r,flash_read(a),sizeof r);
        if (!consistent(&r)) continue;
        if (!b->latest || (int32_t)(r.seq-b->record.seq)>0) {
            b->latest=a;
            b->record=r;
        }
    }
    return b->latest!=0;
}

static bool erased(uint32_t address) {
    const uint8_t *p=flash_read(address);
    for (unsigned i=0;i<sizeof(record_t);i++) if (p[i]!=0xff) return false;
    return true;
}

bool journal_save(boot_t *b, record_t r) {
    memcpy(r.magic,"DRJ1",4);
    r.seq=b->latest ? b->record.seq+1u : 1u;
    if (!r.seq) r.seq=1;
    r.crc=journal_crc(&r,56);
    r.commit=LOG_COMMIT;
    if (!consistent(&r)) return false;
    /* Never erase or program the sector containing the last committed record. */
    const bool first=b->latest==0 || b->latest>=LOG_B;
    const uint32_t begin=first?LOG_A:LOG_B,end=first?LOG_B:LOG_END;
    uint32_t pos=begin;
    for (;pos<end;pos+=sizeof r) if (erased(pos)) break;
    if (pos==end) {
        if (!flash_erase(first?3:4)) return false;
        pos=begin;
    }
    if (!flash_write(pos,&r,60) || memcmp(flash_read(pos),&r,60)) return false;
    /* A reported write error may come after all commit bits landed. The
     * exact readback decides so we never allocate the same sequence twice. */
    (void)flash_write(pos+60,&r.commit,4);
    if (memcmp(flash_read(pos),&r,sizeof r)) return false;
    b->latest=pos;
    b->record=r;
    return true;
}
