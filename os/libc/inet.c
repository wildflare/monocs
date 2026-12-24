// IPv4・IPv6 のアドレスと文字列: inet_pton inet_ntop inet_aton inet_addr inet_ntoa（glibc と同じ動き。IPv6 の形は inet6.c）

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../api/include/arpa/inet.h"
#include "inet6.h"

// "a.b.c.d"（10 進、それぞれ 0〜255、先頭の 0 は不可。inet_pton と同じく厳しく）
static bool parse_dotted(const char *s, uint32_t *out)
{
    uint32_t a = 0;
    for (int part = 0; part < 4; part++) {
        if (!isdigit((unsigned char)*s))
            return false;
        unsigned v = 0;
        int digits = 0;
        const char *start = s;
        while (isdigit((unsigned char)*s)) {
            v = v * 10 + (unsigned)(*s++ - '0');
            if (++digits > 3 || v > 255)
                return false;
        }
        if (digits > 1 && *start == '0')
            return false;
        a = a << 8 | v;
        if (part < 3 && *s++ != '.')
            return false;
    }
    if (*s)
        return false;
    *out = a;
    return true;
}

int inet_pton(int af, const char *restrict src, void *restrict dst)
{
    if (af == AF_INET6) {
        uint8_t v6[16];
        if (!inet6_parse(src, v6))
            return 0;
        memcpy(dst, v6, 16);
        return 1;
    }
    if (af != AF_INET) {
        errno = EAFNOSUPPORT;
        return -1;
    }
    uint32_t a;
    if (!parse_dotted(src, &a))
        return 0;
    struct in_addr in = {htonl(a)};
    memcpy(dst, &in, sizeof in);
    return 1;
}

const char *inet_ntop(int af, const void *restrict src, char *restrict dst, socklen_t size)
{
    if (af != AF_INET && af != AF_INET6) {
        errno = EAFNOSUPPORT;
        return nullptr;
    }
    char buf[INET6_ADDRSTRLEN];
    const uint8_t *b = src;
    if (af == AF_INET6)
        inet6_format(b, buf);
    else
        snprintf(buf, sizeof buf, "%u.%u.%u.%u", b[0], b[1], b[2], b[3]);
    size_t n = strlen(buf);
    if (n >= size) {
        errno = ENOSPC;
        return nullptr;
    }
    memcpy(dst, buf, n + 1);
    return dst;
}

// inet_aton: glibc と同じく a、a.b、a.b.c、a.b.c.d の形と、8 進（0 で始まる）・16 進（0x）も受ける
int inet_aton(const char *cp, struct in_addr *inp)
{
    unsigned long parts[4];
    int n = 0;
    const char *s = cp;
    for (;;) {
        if (!isdigit((unsigned char)*s))
            return 0;
        char *end;
        unsigned long v = strtoul(s, &end, 0);
        if (end == s || n == 4)
            return 0;
        parts[n++] = v;
        s = end;
        if (*s == '.') {
            s++;
            continue;
        }
        if (*s && !isspace((unsigned char)*s))
            return 0;
        break;
    }
    unsigned long a;
    switch (n) {
    case 1: a = parts[0]; if (a > 0xffffffffUL) return 0; break;
    case 2: if (parts[0] > 255 || parts[1] > 0xffffff) return 0; a = parts[0] << 24 | parts[1]; break;
    case 3: if (parts[0] > 255 || parts[1] > 255 || parts[2] > 0xffff) return 0;
            a = parts[0] << 24 | parts[1] << 16 | parts[2]; break;
    default: if (parts[0] > 255 || parts[1] > 255 || parts[2] > 255 || parts[3] > 255) return 0;
             a = parts[0] << 24 | parts[1] << 16 | parts[2] << 8 | parts[3]; break;
    }
    if (inp)
        inp->s_addr = htonl((uint32_t)a);
    return 1;
}

in_addr_t inet_addr(const char *cp)
{
    struct in_addr in;
    return inet_aton(cp, &in) ? in.s_addr : INADDR_NONE;
}

char *inet_ntoa(struct in_addr in)
{
    static char buf[INET_ADDRSTRLEN];
    inet_ntop(AF_INET, &in, buf, sizeof buf);
    return buf;
}
