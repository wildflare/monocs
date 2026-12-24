// os/libc/iconv.c を glibc の iconv とすべての文字で比べる（Linux。tools/libc/test_iconv.sh）
#include <errno.h>
#include <iconv.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <sys/types.h>
#define ICONV_LINUX_TEST 1
#define iconv_open my_iconv_open
#define iconv_close my_iconv_close
#define iconv my_iconv
#include "../../os/libc/iconv.c"
#include "../../os/libc/iconv_codec.c"
#include "../../os/libc/iconv_tab.c"
#undef iconv_open
#undef iconv_close
#undef iconv

static long fails;
static const char *cur;

// 1 回の変換を両方で。out の大きさは osz
struct res {
    size_t r;
    int e;
    size_t il, ol;
    uint8_t out[512];
};
static void run1(bool mine, iconv_t cd, const uint8_t *in, size_t n, size_t osz, bool flush, struct res *rs)
{
    char *ip = (char *)in, *op = (char *)rs->out;
    size_t il = n, ol = osz;
    errno = 0;
    rs->r = mine ? my_iconv(cd, &ip, &il, &op, &ol) : iconv(cd, &ip, &il, &op, &ol);
    rs->e = rs->r == (size_t)-1 ? errno : 0;
    if (flush && rs->r != (size_t)-1) {
        if (mine)
            my_iconv(cd, NULL, NULL, &op, &ol);
        else
            iconv(cd, NULL, NULL, &op, &ol);
    }
    rs->il = il;
    rs->ol = osz - ol;
}

static void report(const char *what, const uint8_t *in, size_t n, const struct res *a, const struct res *b)
{
    if (++fails > 40)
        return;
    printf("DIFF %s %s: in=", cur, what);
    for (size_t i = 0; i < n; i++)
        printf("%02x", in[i]);
    printf("\n  glibc r=%zd e=%d left=%zu out=", (ssize_t)a->r, a->e, a->il);
    for (size_t i = 0; i < a->ol; i++)
        printf("%02x", a->out[i]);
    printf("\n  mine  r=%zd e=%d left=%zu out=", (ssize_t)b->r, b->e, b->il);
    for (size_t i = 0; i < b->ol; i++)
        printf("%02x", b->out[i]);
    printf("\n");
}

static bool same(const struct res *a, const struct res *b)
{
    return a->r == b->r && a->e == b->e && a->il == b->il && a->ol == b->ol && !memcmp(a->out, b->out, a->ol);
}

static void compare(const char *to, const char *from, const uint8_t *in, size_t n, size_t osz, const char *what)
{
    static iconv_t g, m;
    static char gto[64], gfrom[64];
    if (strcmp(gto, to) || strcmp(gfrom, from)) {
        if (g)
            iconv_close(g), my_iconv_close(m);
        g = iconv_open(to, from);
        m = my_iconv_open(to, from);
        snprintf(gto, sizeof gto, "%s", to);
        snprintf(gfrom, sizeof gfrom, "%s", from);
        if (g == (iconv_t)-1 && m == (iconv_t)-1) {     // どちらも開けない組み合わせ（WCHAR_T どうし）
            gto[0] = 0;
            g = m = NULL;
            return;
        }
        if (g == (iconv_t)-1 || m == (iconv_t)-1) {
            printf("DIFF open %s <- %s: glibc %d mine %d\n", to, from, g != (iconv_t)-1, m != (iconv_t)-1);
            fails++;
            exit(1);
        }
    }
    iconv(g, NULL, NULL, NULL, NULL);
    my_iconv(m, NULL, NULL, NULL, NULL);
    struct res a, b;
    run1(false, g, in, n, osz, true, &a);
    run1(true, m, in, n, osz, true, &b);
    if (!same(&a, &b))
        report(what, in, n, &a, &b);
}

static const char *all_names(int idx)
{
    for (size_t i = 0; i < sizeof ic_names / sizeof *ic_names; i++)
        if (ic_names[i].idx == idx)
            return ic_names[i].name;
    return NULL;
}

// 正式な名前（gen_iconv.c と同じ）
static const char *canon[64];

static uint32_t rnd_state = 12345;
static uint32_t rnd(void)
{
    rnd_state ^= rnd_state << 13;
    rnd_state ^= rnd_state >> 17;
    rnd_state ^= rnd_state << 5;
    return rnd_state;
}

int main(int argc, char **argv)
{
    int nall = IC_NUNI + IC_NTAB;
    // 正式な名前は、それぞれの番号の、表で最初に出てくる名前でよい（どれも同じ符号を指す）
    for (int i = 0; i < nall; i++)
        canon[i] = all_names(i);
    const char *only = argc > 1 && strcmp(argv[1], "-") ? argv[1] : NULL;
    if (argc > 2)
        rnd_state = (uint32_t)strtoul(argv[2], NULL, 0) | 1;     // 乱数の種

    // 名前: 表のすべての名前（小文字にしたものも）が、glibc と同じく開ける。ないものは両方とも開けない
    for (size_t i = 0; i < sizeof ic_names / sizeof *ic_names; i++) {
        char low[64];
        size_t k;
        for (k = 0; ic_names[i].name[k]; k++)
            low[k] = (char)(ic_names[i].name[k] | (ic_names[i].name[k] >= 'A' && ic_names[i].name[k] <= 'Z' ? 0x20 : 0));
        low[k] = 0;
        const char *v[] = { ic_names[i].name, low };
        for (int j = 0; j < 2; j++) {
            iconv_t g = iconv_open("UTF-8", v[j]), m = my_iconv_open("UTF-8", v[j]);
            if ((g == (iconv_t)-1) != (m == (iconv_t)-1)) {
                printf("DIFF name %s: glibc %d mine %d\n", v[j], g != (iconv_t)-1, m != (iconv_t)-1);
                fails++;
            }
            if (g != (iconv_t)-1)
                iconv_close(g);
            if (m != (iconv_t)-1)
                my_iconv_close(m);
        }
    }
    const char *junk[] = { "NO-SUCH", "UTF-9", "LATIN-1", "SJIS-X", "ISO-8859-99", "UTF-8/IGNORE" };
    for (size_t i = 0; i < sizeof junk / sizeof *junk; i++)
        if (my_iconv_open("UTF-8", junk[i]) != (iconv_t)-1 || iconv_open("UTF-8", junk[i]) != (iconv_t)-1) {
            printf("DIFF junk name %s\n", junk[i]);
            fails++;
        }

    for (int c = 0; c < nall; c++) {
        cur = canon[c];
        if (only && strcmp(only, cur))
            continue;
        long before = fails;
        uint8_t in[8];
        // 読む: 1・2 バイトのすべての列、3 バイト（0x8F・0x1B・UTF-8 の頭）、乱数の列
        for (unsigned b = 0; b < 256; b++) {
            in[0] = (uint8_t)b;
            compare("UCS-4LE", cur, in, 1, 64, "decode1");
            for (unsigned k = 0; k < 256; k++) {
                in[1] = (uint8_t)k;
                compare("UCS-4LE", cur, in, 2, 64, "decode2");
            }
        }
        for (unsigned k = 0; k < 65536; k++) {
            static const uint8_t heads[] = { 0x8F, 0x1B, 0xE3, 0xF0, 0xED };
            for (size_t h = 0; h < sizeof heads; h++) {
                in[0] = heads[h];
                in[1] = (uint8_t)(k >> 8);
                in[2] = (uint8_t)k;
                compare("UCS-4LE", cur, in, 3, 64, "decode3");
            }
        }
        for (int i = 0; i < 200000; i++) {
            size_t n = 1 + rnd() % 8;
            for (size_t k = 0; k < n; k++)
                in[k] = (uint8_t)(rnd() % 4 == 0 ? rnd() : "\x00\x41\x1b\x24\x28\x42\x4a\xa1\x81\xfe\xff\xd8\xdc\x8f\x80\xe3"[rnd() % 16]);
            compare("UCS-4LE", cur, in, n, 64, "decode-random");
        }
        // 書く: すべての文字（と範囲の外）
        for (uint32_t u = 0; u <= 0x110001; u++) {
            uint32_t v = u == 0x110001 ? 0x7FFFFFFF : u;
            compare(cur, "UCS-4LE", (const uint8_t *)&v, 4, 64, "encode");
        }
        printf("%s: %s\n", cur, fails == before ? "ok" : "DIFF");
        fflush(stdout);
    }
    // 乱数の文字列を、いろいろな組み合わせ・小さな出力の大きさ・//IGNORE で
    static const uint32_t pool[] = { 'A', 'z', ' ', '\n', '\\', '~', 0xA5, 0x203E, 0xE9, 0xFC, 0x20AC, 0x3042, 0x30A2,
                                     0x65E5, 0x672C, 0xFF76, 0x2460, 0x1F600, 0xFEFF, 0x4E02, 0x7E8A, 0x0416, 0x05D0 };
    for (int i = 0; i < 300000 && !only; i++) {
        int a = (int)(rnd() % (unsigned)nall), b = (int)(rnd() % (unsigned)nall);
        uint32_t s[12];
        size_t n = 1 + rnd() % 12;
        for (size_t k = 0; k < n; k++)
            s[k] = pool[rnd() % (sizeof pool / sizeof *pool)];
        // まず UCS-4LE から a に（書けた分だけ）
        iconv_t g = iconv_open(canon[a], "UCS-4LE");
        uint8_t mid[256];
        char *ip = (char *)s, *op = (char *)mid;
        size_t il = n * 4, ol = sizeof mid;
        iconv(g, &ip, &il, &op, &ol);
        iconv(g, NULL, NULL, &op, &ol);
        iconv_close(g);
        size_t ml = sizeof mid - ol;
        char to[80];
        snprintf(to, sizeof to, "%s%s", canon[b], rnd() % 3 == 0 ? "//IGNORE" : "");
        cur = to;
        compare(to, canon[a], mid, ml, 1 + rnd() % 64, canon[a]);
    }
    printf(fails ? "test_iconv: %ld DIFF\n" : "test_iconv: ok\n", fails);
    return fails != 0;
}
