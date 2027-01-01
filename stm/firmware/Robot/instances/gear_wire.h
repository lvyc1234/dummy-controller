#pragma once

// Shared by the REF1 ASCII input and the ESP32 WSS allowlist.
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

// CRC-16/CCITT-FALSE over ASCII up to and including ISO for writes.
static inline uint16_t gear_crc(const char *s, size_t len)
{
    uint16_t crc = 0xffffu;
    for (size_t i = 0; i < len; ++i) {
        crc ^= (uint16_t)((uint16_t)(uint8_t)s[i] << 8);
        for (unsigned bit = 0; bit < 8; ++bit)
            crc = (uint16_t)((crc << 1) ^ ((crc & 0x8000u) ? 0x1021u : 0u));
    }
    return crc;
}

// #GEAR <u32> <six signed ratios in motor turns per joint turn> ISO <CRC>
// No terminator is required. Commit outputs only after the entire line passes.
static inline bool gear_parse_write(const char *s, size_t len,
                                    uint32_t *revision, int16_t axis[6])
{
    if (!s || len < 28 || len > 55 || memcmp(s, "#GEAR ", 6) != 0 ||
        memcmp(s + len - 9, " ISO ", 5) != 0) return false;
    const size_t end = len - 9;
    size_t i = 6;
    uint32_t rev = 0;
    if (s[i] < '0' || s[i] > '9' || (s[i] == '0' && s[i + 1] != ' ')) return false;
    while (i < end && s[i] >= '0' && s[i] <= '9') {
        const unsigned digit = (unsigned)(s[i++] - '0');
        if (rev > (UINT32_MAX - digit) / 10u) return false;
        rev = rev * 10u + digit;
    }
    if (i >= end || s[i++] != ' ') return false;
    int16_t values[6];
    for (unsigned j = 0; j < 6; ++j) {
        const bool negative = i < end && s[i] == '-';
        if (negative) ++i;
        if (i >= end || s[i] < '1' || s[i] > '9') return false;
        int ratio = 0;
        do {
            ratio = ratio * 10 + (s[i++] - '0');
            if (ratio > 100) return false;
        } while (i < end && s[i] >= '0' && s[i] <= '9');
        values[j] = (int16_t)(negative ? -ratio : ratio);
        if (j < 5 && (i >= end || s[i++] != ',')) return false;
    }
    if (i != end) return false;
    const uint16_t crc = gear_crc(s, len - 5);
    for (unsigned k = 0; k < 4; ++k)
        if (s[len - 4 + k] != "0123456789ABCDEF"[(crc >> (12 - 4 * k)) & 15u]) return false;
    if (revision) *revision = rev;
    if (axis) memcpy(axis, values, sizeof(values));
    return true;
}
