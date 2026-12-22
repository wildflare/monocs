// inet6_parse・inet6_format（os/libc/inet6.c）を glibc の inet_pton・inet_ntop と比べる（test_inet6.sh）
#include <arpa/inet.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../../os/libc/inet6.h"

static long nbad, nok;

static void check_parse(const char *s)
{
    uint8_t a[16], b[16];
    int g = inet_pton(AF_INET6, s, a);
    bool m = inet6_parse(s, b);
    nok += g == 1;
    if ((g == 1) != m || (m && memcmp(a, b, 16))) {
        if (nbad++ < 20)
            printf("parse \"%s\": glibc %d, monocs %d\n", s, g, m);
    }
}

int main(int argc, char **argv)
{
    srandom(argc > 1 ? (unsigned)atoi(argv[1]) : 1);
    static const char *const fixed[] = {"", ":", "::", ":::", "::1", "1::", "1:", ":1", "1:2:3:4:5:6:7:8", "1:2:3:4:5:6:7::",
        "::2:3:4:5:6:7:8", "1:2:3:4:5:6:7:8::", "1::2::3", "::1.2.3.4", "::ffff:1.2.3.4", "1:2:3:4:5:6:1.2.3.4",
        "1:2:3:4:5:6:7:1.2.3.4", "::1.2.3", "::1.2.3.4.5", "::01.2.3.4", "::256.1.1.1", "12345::", "::g", "fe80::1%lo",
        "::0001", "::00001", "1.2.3.4", "1:2:3:4:5:6:7", "::1.2.3.4:5", "::0.0.0.0", "::00.0.0.0", "::1 ", " ::1", "::.1.2.3"};
    for (size_t i = 0; i < sizeof fixed / sizeof fixed[0]; i++)
        check_parse(fixed[i]);
    for (long k = 0; k < 3000000; k++) {
        uint8_t a[16];
        unsigned zero = (unsigned)random(), kind = (unsigned)random() % 8;
        for (int i = 0; i < 16; i++)
            a[i] = (zero >> (i / 2)) & 1 ? 0 : (uint8_t)random();
        if (kind < 2)
            memset(a, 0, kind ? 10 : 12);
        if (kind == 1)
            a[10] = a[11] = 0xff;
        char g[64], m[46];
        inet_ntop(AF_INET6, a, g, sizeof g);
        inet6_format(a, m);
        if (strcmp(g, m) && nbad++ < 20)
            printf("format: glibc %s, monocs %s\n", g, m);
        // 1 文字を変える・消す・足して読む
        size_t n = strlen(g), at = (size_t)random() % (n + 1);
        static const char set[] = ":::..0123fgF";
        switch (random() % 4) {
        case 0: break;
        case 1: if (at < n) g[at] = set[random() % 12]; break;
        case 2: memmove(g + at, g + at + (at < n), n - at + (at >= n)); break;
        default: memmove(g + at + 1, g + at, n - at + 1); g[at] = set[random() % 12];
        }
        check_parse(g);
        // でたらめな並び
        char r[24];
        int len = (int)(random() % 20);
        for (int i = 0; i < len; i++)
            r[i] = ":::12.f0"[random() % 8];
        r[len] = '\0';
        check_parse(r);
    }
    printf("%s: %ld valid strings, %ld mismatches\n", nbad ? "DIFF" : "ok", nok, nbad);
    return nbad != 0;
}
