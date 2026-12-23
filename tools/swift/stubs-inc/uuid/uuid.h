#pragma once
// Header-only stand-in for libuuid (swift::UUID); both generators are random v4.
#include <stdlib.h>
#include <string.h>

typedef unsigned char uuid_t[16];

static inline void uuid_generate_random(uuid_t out) {
    arc4random_buf(out, 16);
    out[6] = (unsigned char)((out[6] & 0x0F) | 0x40);
    out[8] = (unsigned char)((out[8] & 0x3F) | 0x80);
}
static inline void uuid_generate_time(uuid_t out) { uuid_generate_random(out); }
static inline void uuid_clear(uuid_t u) { memset(u, 0, 16); }
static inline int uuid_compare(const uuid_t a, const uuid_t b) { return memcmp(a, b, 16); }
static inline void uuid_unparse_upper(const uuid_t u, char* out) {
    static const char digits[] = "0123456789ABCDEF";
    int n = 0;
    for (int i = 0; i < 16; i++) {
        if (i == 4 || i == 6 || i == 8 || i == 10)
            out[n++] = '-';
        out[n++] = digits[u[i] >> 4];
        out[n++] = digits[u[i] & 15];
    }
    out[n] = 0;
}
static inline int uuid_parse(const char* s, uuid_t out) {
    int n = 0;
    for (int i = 0; i < 36; i++) {
        if (i == 8 || i == 13 || i == 18 || i == 23) {
            if (s[i] != '-')
                return -1;
            continue;
        }
        int v;
        char c = s[i];
        if (c >= '0' && c <= '9') v = c - '0';
        else if (c >= 'a' && c <= 'f') v = c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') v = c - 'A' + 10;
        else return -1;
        if (n & 1) out[n / 2] = (unsigned char)(out[n / 2] | v);
        else out[n / 2] = (unsigned char)(v << 4);
        n++;
    }
    return s[36] == 0 ? 0 : -1;
}
