#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

enum {
    SLOT_A=0, SLOT_B=1,
    CONFIRMED=0, PENDING=1, TRYING=2,
    NORMAL=0, AUTO_ROLLBACK=1, MANUAL_ROLLBACK=2,
    UART_PORT=1, USB_PORT=2
};
#define SLOT_NONE UINT32_MAX
#define APP_BASE(slot) ((slot)==0 ? 0x08020000u : 0x08080000u)
#define APP_SIZE 0x5fe00u
#define HEADER_AT(slot) (APP_BASE(slot)+APP_SIZE)
#define LOG_A 0x0800C000u
#define LOG_B 0x08010000u
#define LOG_END 0x08020000u
#define LOG_COMMIT 0xc001c0deu
#define LINE_LIMIT 1060u

typedef struct {
    uint8_t magic[8], board[16];
    char version[16];
    uint32_t base, size, code, flags;
    uint8_t digest[32], reserved[8], signature[64];
} manifest_t;

typedef struct {
    uint8_t magic[4];
    uint32_t seq, state, active, version, alt, previous, reason;
    uint8_t reserved[24];
    uint32_t crc, commit;
} record_t;
_Static_assert(sizeof(manifest_t)==160 && offsetof(manifest_t,signature)==96, "manifest");
_Static_assert(sizeof(record_t)==64 && offsetof(record_t,crc)==56, "journal");

typedef struct {
    record_t record;
    uint32_t latest;
    uint32_t running, valid[2], last, started, owner, written;
    manifest_t incoming;
    bool maintenance, reboot;
} boot_t;

const uint8_t *flash_read(uint32_t addr);
bool flash_erase(unsigned sector);
bool flash_write(uint32_t addr, const void *data, size_t n);
uint32_t clock_ms(void);
void wdg_feed(void);
void send_reply(unsigned port, const char *s);
void boot_init(boot_t *b, uint32_t confirmation);
void boot_poll(boot_t *b);
void boot_cmd(boot_t *b, unsigned port, const char *line);
void boot_receive(boot_t *b, unsigned port, int byte);
uint32_t journal_crc(const void *bytes, size_t n);
bool journal_load(boot_t *b);
bool journal_save(boot_t *b, record_t r);
bool header_valid(const manifest_t *h, unsigned slot);
bool image_valid(const manifest_t *h, unsigned slot);
void usb_start(void);
void usb_stop(void);
int usb_next(void);
void usb_reply(const char *text);
