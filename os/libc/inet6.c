// IPv6 のアドレスの文字列との変換（netdb.c の inet_pton・inet_ntop が使う。2026-12-22）。動きは glibc と同じ
// （tools/libc/test_inet6.sh が Linux で比べる）。形は RFC 4291 の 2.2、書くときは RFC 5952
#include <stdio.h>
#include <string.h>
#include "inet6.h"

static int hexval(char c)
{
    return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

// 終わりに置ける IPv4 の形（10 進 4 つ。先頭の 0 は不可）
static bool parse_v4(const char *s, uint8_t out[4])
{
    for (int part = 0; part < 4; part++) {
        unsigned v = 0;
        int digits = 0;
        while (*s >= '0' && *s <= '9') {
            if (digits && v == 0)
                return false;
            v = v * 10 + (unsigned)(*s++ - '0');
            digits++;
            if (v > 255)
                return false;
        }
        if (!digits || *s != (part < 3 ? '.' : '\0'))
            return false;
        s++;
        out[part] = (uint8_t)v;
    }
    return true;
}

bool inet6_parse(const char *s, uint8_t out[16])
{
    uint8_t b[16] = {0};
    int n = 0, gap = -1;    // 書いたバイト数、「::」の場所
    if (*s == ':' && *++s != ':')
        return false;
    // ここで s は、頭が「::」なら 2 つ目の「:」
    while (*s) {
        if (*s == ':') {    // 「::」の 2 つ目
            if (gap >= 0)
                return false;
            gap = n;
            s++;
            continue;
        }
        const char *start = s;
        unsigned v = 0;
        int digits = 0;
        while (hexval(*s) >= 0) {
            v = v << 4 | (unsigned)hexval(*s++);
            if (++digits > 4)
                return false;
        }
        if (*s == '.') {
            if (n > 12 || !parse_v4(start, b + n))
                return false;
            n += 4;
            break;
        }
        if (!digits || n > 14)
            return false;
        b[n++] = (uint8_t)(v >> 8);
        b[n++] = (uint8_t)v;
        if (*s == ':') {
            if (!*++s)
                return false;   // 「:」1 つで終わる
        } else if (*s) {
            return false;
        }
    }
    if (gap >= 0) {
        if (n == 16)
            return false;
        memmove(b + 16 - (n - gap), b + gap, (size_t)(n - gap));
        memset(b + gap, 0, (size_t)(16 - n));
    } else if (n != 16) {
        return false;
    }
    memcpy(out, b, 16);
    return true;
}

void inet6_format(const uint8_t a[16], char out[46])
{
    unsigned w[8];
    for (int i = 0; i < 8; i++)
        w[i] = (unsigned)(a[2 * i] << 8 | a[2 * i + 1]);
    int best = -1, len = 0;     // いちばん長い 0 の並び（2 つ以上。同じ長さなら前のもの）
    for (int i = 0; i < 8;) {
        int j = i;
        while (j < 8 && w[j] == 0)
            j++;
        if (j - i >= 2 && j - i > len) {
            best = i;
            len = j - i;
        }
        i = j > i ? j : i + 1;
    }
    char *p = out;
    for (int i = 0; i < 8; i++) {
        if (best >= 0 && i >= best && i < best + len) {
            if (i == best)
                *p++ = ':';
            continue;
        }
        if (i)
            *p++ = ':';
        // IPv4 を埋めたもの（::a.b.c.d と ::ffff:a.b.c.d）
        if (i == 6 && best == 0 && (len == 6 || (len == 5 && w[5] == 0xffff))) {
            p += snprintf(p, 16, "%u.%u.%u.%u", a[12], a[13], a[14], a[15]);
            break;
        }
        p += snprintf(p, 5, "%x", w[i]);
    }
    if (best >= 0 && best + len == 8)
        *p++ = ':';
    *p = '\0';
}
