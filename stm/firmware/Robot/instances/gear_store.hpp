#pragma once

#include <stdint.h>
#if defined(STM32F405xx)
#include "stm32f4xx_hal.h"
#elif defined(REF_SLOT_BASE) || defined(__thumb__)
#error "The gear store needs the STM32F405RG 1 MiB flash layout"
#endif

namespace gear {

struct Config {
    uint32_t revision = 0;
    int16_t axis[6] = {50, -50, -50, -50, -50, -30};
};

inline bool valid(const Config& c) {
    for (const int x : c.axis)
        if (!x || x < -100 || x > 100) return false;
    return true;
}

enum class Stored { Empty, Valid, Fault };

namespace store {
// S11 is outside the bootloader's writable area. Reserve only its first
// 16 KiB. The legacy EEPROM image occupies the final 1 KiB. Never call the
// old EEPROM flush routine here: it erases *all* of S11. No wrap or erase.
constexpr uint32_t base = 0x080e0000u;
constexpr unsigned words = 16384 / sizeof(uint32_t);
constexpr unsigned stride = 8;
constexpr unsigned capacity = words / stride;
constexpr uint32_t magic = 0x31524744u; // DGR1
constexpr uint32_t commit = 0x5ac370e1u;
static_assert(base + words * 4 <= 0x080ffc00u && words % stride == 0);

#if defined(STM32F405xx)
static_assert(FLASH_END == 0x080fffffu && FLASH_SECTOR_TOTAL == 12);
inline bool available() {
    return *reinterpret_cast<volatile const uint16_t*>(FLASHSIZE_BASE) == 1024;
}
inline uint32_t read(unsigned i) {
    return reinterpret_cast<volatile const uint32_t*>(base)[i];
}
inline bool begin() {
    return (FLASH->CR & FLASH_CR_LOCK) && HAL_FLASH_Unlock() == HAL_OK;
}
inline void refresh() {
    __DSB();
    FLASH_FlushCaches();
    __DSB();
    __ISB();
}
inline bool finish() {
    const bool ok = HAL_FLASH_Lock() == HAL_OK;
    refresh();
    return ok && (FLASH->CR & FLASH_CR_LOCK);
}
inline bool program(unsigned i, uint32_t value) {
    if (i >= words || read(i) != UINT32_MAX) return false;
    return value == UINT32_MAX ||
           HAL_FLASH_Program(FLASH_TYPEPROGRAM_WORD, base + i * 4, value) == HAL_OK;
}
#else
// One simulated partition shared across host translation units. The same
// reader, validity checks and commit order are used in the firmware.
struct HostFlash {
    uint32_t data[words];
    int remaining = -1;
    int miswrite = -1;
    bool locked = true;
    HostFlash() { for (auto& x : data) x = UINT32_MAX; }
};
inline HostFlash& simulated() { static HostFlash flash; return flash; }
inline bool available() { return true; }
inline uint32_t read(unsigned i) { return simulated().data[i]; }
inline bool begin() {
    auto& f = simulated();
    if (!f.locked) return false;
    f.locked = false;
    return true;
}
inline void refresh() {}
inline bool finish() { simulated().locked = true; return true; }
inline bool program(unsigned i, uint32_t value) {
    auto& f = simulated();
    if (i >= words || f.locked || read(i) != UINT32_MAX) return false;
    if (value == UINT32_MAX) return true;
    if (f.remaining == 0) return false;
    if (f.remaining > 0) --f.remaining;
    f.data[i] = value ^ (int(i) == f.miswrite ? 1u : 0u);
    return true;
}
#endif

// CRC-32/ISO-HDLC over six little-endian words, independent of struct layout.
inline uint32_t crc(const uint32_t* record) {
    uint32_t c = UINT32_MAX;
    for (unsigned i = 0; i < 6; ++i) {
        c ^= record[i];
        for (unsigned bit = 0; bit < 32; ++bit)
            c = (c >> 1) ^ ((c & 1) ? 0xedb88320u : 0u);
    }
    return ~c;
}

inline void encode(const Config& c, uint32_t (&r)[stride]) {
    r[0] = magic;
    r[1] = c.revision;
    for (unsigned i = 0; i < 3; ++i)
        r[2 + i] = uint16_t(c.axis[2 * i]) | (uint32_t(uint16_t(c.axis[2 * i + 1])) << 16);
    r[5] = ~c.revision;
    r[6] = crc(r);
    r[7] = commit;
}

inline bool decode(const uint32_t (&r)[stride], uint32_t expected, Config& c) {
    if (r[0] != magic || r[1] != expected || r[5] != ~expected ||
        r[7] != commit || r[6] != crc(r)) return false;
    c.revision = expected;
    for (unsigned i = 0; i < 6; ++i) {
        const int v = uint16_t(r[2 + i / 2] >> (16 * (i % 2)));
        c.axis[i] = int16_t(v >= 32768 ? v - 65536 : v);
    }
    return valid(c);
}
} // namespace store

// The caller must gate motion on Stored::Valid. Never substitute an older
// ratio after a torn write, an unknown format, a gap or a damaged entry.
inline Stored load(Config& out) {
    out = Config{};
    if (!store::available()) return Stored::Fault;
    Config latest;
    for (unsigned i = 0; i < store::words; i += store::stride) {
        uint32_t r[store::stride];
        r[0] = store::read(i);
        if (r[0] == UINT32_MAX) {
            for (unsigned j = i + 1; j < store::words; ++j)
                if (store::read(j) != UINT32_MAX) return Stored::Fault;
            break;
        }
        for (unsigned j = 1; j < store::stride; ++j) r[j] = store::read(i + j);
        if (!store::decode(r, 1 + i / store::stride, latest)) return Stored::Fault;
    }
    out = latest;
    return latest.revision ? Stored::Valid : Stored::Empty;
}

// Called under the controller's motion mutex while disabled. Program and
// verify the payload before making a slot visible with the last word.
inline bool save(const Config& next) {
    Config old;
    if (!valid(next) || !next.revision || next.revision > store::capacity ||
        load(old) == Stored::Fault || next.revision != old.revision + 1u) return false;
    uint32_t r[store::stride];
    store::encode(next, r);
    const unsigned offset = old.revision * store::stride;
    if (!store::begin()) return false;
    bool ok = true;
    for (unsigned i = 0; ok && i < 7; ++i)
        ok = store::program(offset + i, r[i]);
    store::refresh();
    for (unsigned i = 0; ok && i < 7; ++i)
        ok = store::read(offset + i) == r[i];
    if (ok) ok = store::program(offset + 7, r[7]);
    if (!store::finish() || !ok) return false;
    for (unsigned i = 0; i < store::stride; ++i)
        if (store::read(offset + i) != r[i]) return false;
    return true;
}

} // namespace gear
