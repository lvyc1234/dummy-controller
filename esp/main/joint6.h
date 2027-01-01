#pragma once

// Protocol shared by the STM32 ASCII input and the ESP32 WSS allowlist.
// The fixed closing bracket rejects a truncated last field. Parse the entire
// frame (including embedded NUL checks) before publishing any motion.
#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>

enum { J6_MAX_LINE = 111 }; // J6[ + 12 * 8 + 11 commas + ]

typedef struct {
    float angle[6];  // joint degrees in REF coordinates
    float speed[6];  // REF speed settings, BEFORE any trajectory-mode scaling
} J6Packet;

static inline bool j6_query(const char *s, size_t n) {
    return n == 3 && memcmp(s, "?J6", 3) == 0;
}

static inline bool j6_parse(const char *s, size_t n, J6Packet *out) {
    static const int16_t lo[] = {-170, -73, 35, -180, -120, -720};
    static const int16_t hi[] = { 170,  90,180,  180,  120,  720};
    if (n < 27 || n > J6_MAX_LINE || memcmp(s, "J6[", 3) != 0) return false;
    J6Packet temp;
    size_t i = 3;
    for (unsigned field = 0; field < 12; ++field) {
        size_t start = i;
        bool negative = i < n && s[i] == '-';
        if (negative) ++i;
        if (i == n || s[i] < '0' || s[i] > '9') return false;
        int32_t value = 0;
        while (i < n && s[i] >= '0' && s[i] <= '9') {
            value = value * 10 + (s[i++] - '0');
            if (value > 720 || i - start > 8) return false;
        }
        value *= 1000;
        if (i < n && s[i] == '.') {
            ++i;
            int32_t scale = 100;
            while (i < n && s[i] >= '0' && s[i] <= '9') {
                if (scale == 0) return false;
                value += (s[i++] - '0') * scale;
                scale /= 10;
            }
            if (scale == 100) return false;
        }
        if (i - start > 8 || i >= n || s[i++] != (field == 11 ? ']' : ',')) return false;
        if (negative) value = -value;
        if (field < 6) {
            if (value < 1000 * lo[field] || value > 1000 * hi[field]) return false;
            temp.angle[field] = (float)value / 1000.0f;
        } else {
            if (value < 1000 || value > 100000) return false;
            temp.speed[field - 6] = (float)value / 1000.0f;
        }
    }
    if (i != n) return false;
    if (out) *out = temp;
    return true;
}
