#include "boot.h"
#include <string.h>
#include <stdio.h>

static uint32_t verify_slot(unsigned slot) {
    manifest_t h;
    memcpy(&h,flash_read(HEADER_AT(slot)),sizeof h);
    return image_valid(&h,slot)?h.code:0;
}

static void no_alternate(record_t *r) {
    r->state=CONFIRMED;
    r->alt=SLOT_NONE;
    r->previous=0;
}

static void swap_slots(record_t *r) {
    uint32_t tmp=r->version;
    r->version=r->previous;
    r->previous=tmp;
    r->alt=r->active;
    r->active^=1u;
}

static bool good(const boot_t *b) {
    return b->record.version && b->valid[b->record.active]==b->record.version;
}

static bool other_good(const boot_t *b) {
    return b->record.alt<=1 && b->record.previous && b->valid[b->record.alt]==b->record.previous;
}

void boot_init(boot_t *b,uint32_t confirmation) {
    memset(b,0,sizeof *b);
    b->running=SLOT_NONE;
    b->valid[0]=verify_slot(0);
    b->valid[1]=verify_slot(1);
    b->last=clock_ms();
    if (!journal_load(b)) {
        /* Do not infer a successful trial from the mere presence of an image. */
        b->record.active=SLOT_B;
        b->record.alt=SLOT_NONE;
        b->maintenance=true;
        return;
    }

    record_t r=b->record;
    if (r.state==PENDING && other_good(b)) {
        r.state=TRYING;
        /* Put a TRYING record into *both* journals before jumping. If the
         * newest record is later damaged, a pending trial cannot replay. */
        if (journal_save(b,r) && journal_save(b,r)) {
            b->running=r.alt;
            return;
        }
    }
    if (r.state!=CONFIRMED) {
        if (b->record.state==TRYING && confirmation==r.seq && other_good(b)) {
            const bool had_good=good(b);
            swap_slots(&r);
            r.state=CONFIRMED;
            if (!had_good) no_alternate(&r);
        } else {
            no_alternate(&r);
            r.reason=AUTO_ROLLBACK;
        }
        if (!journal_save(b,r)) {
            b->maintenance=true;
            return;
        }
    }
    if (!good(b) && other_good(b)) {
        swap_slots(&r);
        no_alternate(&r);
        r.reason=AUTO_ROLLBACK;
        if (!journal_save(b,r)) {
            b->maintenance=true;
            return;
        }
    }
    if (good(b)) {
        b->running=b->record.active;
        if (!other_good(b)) no_alternate(&b->record);
    } else {
        /* No confirmed image. The protocol selects slot A for a signed repair. */
        b->record=(record_t){.seq=b->record.seq,.active=SLOT_B,.alt=SLOT_NONE};
        b->maintenance=true;
    }
}

static void fmt_version(char s[16],uint32_t n) {
    snprintf(s,16,"%lu.%lu.%lu",(unsigned long)(n/1000000u),
             (unsigned long)((n/1000u)%1000u),(unsigned long)(n%1000u));
}
static void status(const boot_t *b, unsigned port) {
    const record_t *r=&b->record;
    char text[96],v[16],p[16]="-";
    fmt_version(v,r->version);
    if (r->previous) fmt_version(p,r->previous);
    const char *state=b->owner?"upload":(b->running==SLOT_NONE?"recovery":"boot");
    snprintf(text,sizeof text,"REF1 %c %s %s %s %u",r->active?'B':'A',v,p,state,(unsigned)r->reason);
    send_reply(port,text);
}

static int nibble(unsigned char c) {
    if (c>='0' && c<='9') return c-'0';
    if (c>='a' && c<='f') return c-'a'+10;
    if (c>='A' && c<='F') return c-'A'+10;
    return -1;
}

static bool decode(const char *s, void *output, size_t size) {
    uint8_t *out=output;
    for (size_t i=0;i<size;i++) {
        int hi=nibble(*s++);
        if (hi<0) return false;
        int lo=nibble(*s++);
        if (lo<0) return false;
        out[i]=(uint8_t)((hi<<4)|lo);
    }
    return *s==0;
}

static void cancel(boot_t *b) {
    b->owner=0;
    b->written=0;
    b->last=clock_ms();
    memset(&b->incoming,0,sizeof b->incoming);
}

static bool start(boot_t *b,unsigned port,const char *hex) {
    manifest_t h;
    const unsigned next=b->record.active^1u;
    if (strlen(hex)!=320 || !decode(hex,&h,sizeof h) || !header_valid(&h,next)) {
        send_reply(port,"REF1 ERR HEADER");
        return false;
    }
    if (h.code<=b->record.version) {
        send_reply(port,"REF1 ERR VERSION");
        return false;
    }
    record_t r=b->record;
    no_alternate(&r);
    if (!journal_save(b,r)) {
        send_reply(port,"REF1 ERR JOURNAL");
        b->reboot=true;
        return false;
    }
    b->valid[next]=0;
    const unsigned first=next?8:5;
    /* Erase the manifest first. The confirmed app is never touched. */
    for (unsigned i=0;i<3;i++) {
        wdg_feed();
        if (!flash_erase(first+2-i)) {
            send_reply(port,"REF1 ERR ERASE");
            return false;
        }
    }
    b->incoming=h;
    b->written=0;
    b->owner=port;
    b->started=b->last=clock_ms();
    send_reply(port,"REF1 READY");
    return true;
}

static void data(boot_t *b,unsigned port,const char *p) {
    uint32_t offset=0;
    const char *begin=p;
    uint8_t bytes[512];
    while (*p>='0' && *p<='9' && p-begin<6) offset=offset*10u+(uint32_t)(*p++-'0');
    if (p==begin || *p++!=' ' || offset!=b->written) {
        send_reply(port,"REF1 ERR OFFSET");
        return;
    }
    const size_t n=strlen(p);
    if (!n || n>1024 || n%2 || n/2>b->incoming.size-offset || !decode(p,bytes,n/2)) {
        send_reply(port,"REF1 ERR DATA");
        return;
    }
    const uint32_t dest=b->incoming.base+offset;
    if (!flash_write(dest,bytes,n/2) || memcmp(flash_read(dest),bytes,n/2)) {
        cancel(b);
        send_reply(port,"REF1 ERR FLASH");
        return;
    }
    b->written+=(uint32_t)(n/2);
    b->last=clock_ms();
    char reply[36];
    snprintf(reply,sizeof reply,"REF1 OK %lu",(unsigned long)b->written);
    send_reply(port,reply);
}

static void commit(boot_t *b,unsigned port,record_t r) {
    r.state=PENDING;
    if (!journal_save(b,r)) {
        cancel(b);
        send_reply(port,"REF1 ERR JOURNAL");
        b->reboot=true;
        return;
    }
    b->reboot=true;
    send_reply(port,"REF1 REBOOT");
}

static void finish(boot_t *b,unsigned port) {
    if (b->written!=b->incoming.size) {
        send_reply(port,"REF1 ERR SIZE");
        return;
    }
    record_t r=b->record;
    r.alt=r.active^1u;
    if (!image_valid(&b->incoming,r.alt) ||
        !flash_write(HEADER_AT(r.alt),&b->incoming,sizeof b->incoming) ||
        verify_slot(r.alt)!=b->incoming.code) {
        cancel(b);
        send_reply(port,"REF1 ERR VERIFY");
        return;
    }
    r.previous=b->incoming.code;
    r.reason=NORMAL;
    commit(b,port,r);
}

void boot_poll(boot_t *b) {
    const uint32_t now=clock_ms();
    if (b->owner && (now-b->last>=30000 || now-b->started>=600000)) {
        cancel(b);
        b->reboot=b->running!=SLOT_NONE;
    } else if (!b->owner && b->maintenance && b->running!=SLOT_NONE && now-b->last>=60000) {
        b->reboot=true;
    }
}

void boot_cmd(boot_t *b,unsigned port,const char *line) {
    boot_poll(b);
    if (b->reboot || (port!=UART_PORT && port!=USB_PORT)) return;
    if (!strcmp(line,"!REF UPDATE ISOLATED")) {
        if (b->owner) {send_reply(port,"REF1 ERR BUSY");return;}
        b->maintenance=true;
        b->last=clock_ms();
        send_reply(port,"REF1 READY");
        return;
    }
    if (!b->maintenance) return;
    if (!strcmp(line,"?REF")) {status(b,port);return;}
    if (strncmp(line,"REF1 ",5)) return;
    if (b->record.state!=CONFIRMED) {send_reply(port,"REF1 ERR JOURNAL");return;}
    if (b->owner && b->owner!=port) {send_reply(port,"REF1 ERR BUSY");return;}
    if (!strcmp(line,"REF1 ABORT")) {
        cancel(b);
        b->reboot=b->running!=SLOT_NONE;
        send_reply(port,"REF1 ABORTED");
    } else if (!strncmp(line,"REF1 START ",11)) {
        if (b->owner) send_reply(port,"REF1 ERR BUSY");
        else start(b,port,line+11);
    } else if (!strcmp(line,"REF1 ROLLBACK")) {
        if (b->owner) {send_reply(port,"REF1 ERR BUSY");return;}
        if (!other_good(b) || verify_slot(b->record.alt)!=b->record.previous) {
            send_reply(port,"REF1 ERR PREVIOUS");
            return;
        }
        record_t r=b->record;
        r.reason=MANUAL_ROLLBACK;
        commit(b,port,r);
    } else if (!b->owner) send_reply(port,"REF1 ERR IDLE");
    else if (!strncmp(line,"REF1 DATA ",10)) data(b,port,line+10);
    else if (!strcmp(line,"REF1 FINISH")) finish(b,port);
    else send_reply(port,"REF1 ERR COMMAND");
}

/* Separate incremental parsers. Never join fragments from different ports. */
void boot_receive(boot_t *b,unsigned port,int byte) {
    typedef struct {char s[LINE_LIMIT];uint16_t len;bool bad,cr;uint32_t last;} line_t;
    static line_t lines[2];
    if (port!=USB_PORT && port!=UART_PORT) return;
    line_t *l=&lines[port-1];
    if (clock_ms()-l->last>2000 || byte==-2) {
        l->len=0;
        l->bad=l->cr=false;
    }
    l->last=clock_ms();
    if (byte==-2) return;
    if (byte=='\n') {
        l->s[l->len]=0;
        if (!l->bad) boot_cmd(b,port,l->s);
        else if (b->maintenance) send_reply(port,"REF1 ERR LINE");
        l->len=0;
        l->bad=l->cr=false;
    } else if (l->cr) l->bad=true;
    else if (byte=='\r') l->cr=true;
    else if (byte<32 || byte>126 || l->len>=sizeof(l->s)-1) l->bad=true;
    else if (!l->bad) l->s[l->len++]=(char)byte;
}
