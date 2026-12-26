// iconv の表（lib/iconv/iconv_table.h）を、Pi 5 の glibc の iconv から作る（2026-12-18）。
//   gcc -O2 -o /tmp/gen_iconv tools/gen_iconv.c && /tmp/gen_iconv > lib/iconv/iconv_table.h
// 作るもの:
//   - 1 バイトの符号（ISO-8859-*、CP125*、KOI8-*、IBM437・850・866）の 0x80〜0xFF の表
//   - JIS X 0208・JIS X 0212 の 94×94 の表（glibc の EUC-JP から）
//   - 表の符号ごとの、バイトの種類（1・2・3 バイトの頭）、途中で切れた列の扱い、
//     「決まった作り方（base）」と glibc が違うところの例外（読むとき・書くとき）
//   - 名前の別名（glibc の gconv-modules と、glibc に組み込みのもの）
// lib/iconv/iconv.c と同じ作り方（base と、読む表を逆にした書く表）をここでもまねて、全部の文字で glibc と
// 同じになるように例外を作る。tools/libc/test_iconv.sh が、できたものを glibc とすべての文字で比べる
#include <ctype.h>
#include <errno.h>
#include <iconv.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define NONE 0xFFFFFFFFu

// 1 回の変換: in を from で読んで UCS-4LE に。戻り値: 文字の数（-1 ILSEQ、-2 INVAL、-3 そのほか）
static int to_ucs(iconv_t cd, const uint8_t *in, size_t n, uint32_t *out, int max)
{
    iconv(cd, NULL, NULL, NULL, NULL);
    char *ip = (char *)in, *op = (char *)out;
    size_t il = n, ol = (size_t)max * 4;
    size_t r = iconv(cd, &ip, &il, &op, &ol);
    if (r == (size_t)-1)
        return errno == EILSEQ ? -1 : errno == EINVAL ? -2 : -3;
    return (int)((op - (char *)out) / 4);
}

// u（1 文字）を cd で書く。戻り値: バイト数（-1 は書けない）
static int from_ucs(iconv_t cd, uint32_t u, uint8_t *out)
{
    iconv(cd, NULL, NULL, NULL, NULL);
    char *ip = (char *)&u, *op = (char *)out;
    size_t il = 4, ol = 16;
    size_t r = iconv(cd, &ip, &il, &op, &ol);
    if (r == (size_t)-1)
        return -1;
    if (r != 0) {
        fprintf(stderr, "gen_iconv: irreversible %x\n", u);
        exit(1);
    }
    return (int)(op - (char *)out);
}

static iconv_t open_or_die(const char *to, const char *from)
{
    iconv_t cd = iconv_open(to, from);
    if (cd == (iconv_t)-1) {
        fprintf(stderr, "gen_iconv: cannot open %s <- %s\n", to, from);
        exit(1);
    }
    return cd;
}

// ---- 符号の一覧。順番は lib/iconv/iconv.c の enum と同じにする ----
// Unicode の仲間と ISO-2022-JP は iconv.c が自分で扱う（表は要らない）。名前の別名だけここで作る
static const char *const uni_names[] = {
    "UTF-8", "UTF-16", "UTF-16LE", "UTF-16BE", "UCS-2", "UCS-2LE", "UCS-2BE", "UNICODE",
    "UTF-32", "UTF-32LE", "UTF-32BE", "UCS-4", "UCS-4LE", "WCHAR_T", "ANSI_X3.4-1968", "ISO-2022-JP",
};
#define NUNI (int)(sizeof uni_names / sizeof *uni_names)

enum { T_SB, T_SJIS, T_EUC, T_CP932 };     // T_CP932 は T_SJIS に、利用者定義の領域（F040〜F9FC → U+E000〜）を足したもの
static const struct {
    const char *name;
    int type;
} tab_cs[] = {
    { "ISO-8859-1", T_SB },  { "ISO-8859-2", T_SB },  { "ISO-8859-3", T_SB },  { "ISO-8859-4", T_SB },
    { "ISO-8859-5", T_SB },  { "ISO-8859-6", T_SB },  { "ISO-8859-7", T_SB },  { "ISO-8859-8", T_SB },
    { "ISO-8859-9", T_SB },  { "ISO-8859-10", T_SB }, { "ISO-8859-11", T_SB }, { "ISO-8859-13", T_SB },
    { "ISO-8859-14", T_SB }, { "ISO-8859-15", T_SB }, { "ISO-8859-16", T_SB },
    { "CP1250", T_SB },      { "CP1251", T_SB },      { "CP1252", T_SB },      { "CP1253", T_SB },
    { "CP1254", T_SB },      { "CP1256", T_SB },      { "CP1257", T_SB },
    { "KOI8-R", T_SB },      { "KOI8-U", T_SB },      { "IBM437", T_SB },
    { "IBM850", T_SB },      { "IBM866", T_SB },
    { "SJIS", T_SJIS },      { "CP932", T_CP932 },     { "EUC-JP", T_EUC },
};
#define NTAB (int)(sizeof tab_cs / sizeof *tab_cs)

// glibc に組み込みの名前（gconv-modules にない）。どれも開けて、同じ動きをすることを下で確かめる
static const struct {
    const char *alias, *canon;
} builtin[] = {
    { "UTF8", "UTF-8" },          { "ISO-10646/UTF8", "UTF-8" },   { "ISO-10646/UTF-8", "UTF-8" },
    { "ISO-IR-193", "UTF-8" },    { "OSF05010001", "UTF-8" },
    { "UTF16", "UTF-16" },        { "UTF16LE", "UTF-16LE" },       { "UTF16BE", "UTF-16BE" },
    { "UCS2", "UCS-2" },          { "ISO-10646/UCS2", "UCS-2" },   { "OSF00010100", "UCS-2" },
    { "OSF00010101", "UCS-2" },   { "OSF00010102", "UCS-2" },      { "UNICODELITTLE", "UCS-2LE" },
    { "UNICODEBIG", "UCS-2BE" },  { "CSUNICODE", "UNICODE" },
    { "UTF32", "UTF-32" },        { "UTF32LE", "UTF-32LE" },       { "UTF32BE", "UTF-32BE" },
    { "UCS4", "UCS-4" },          { "UCS-4BE", "UCS-4" },          { "ISO-10646/UCS4", "UCS-4" },
    { "CSUCS4", "UCS-4" },        { "ISO-10646", "UCS-4" },        { "10646-1:1993", "UCS-4" },
    { "10646-1:1993/UCS4", "UCS-4" }, { "OSF00010104", "UCS-4" },  { "OSF00010105", "UCS-4" },
    { "OSF00010106", "UCS-4" },
    { "ANSI_X3.4", "ANSI_X3.4-1968" }, { "ISO-IR-6", "ANSI_X3.4-1968" }, { "ANSI_X3.4-1986", "ANSI_X3.4-1968" },
    { "ISO_646.IRV:1991", "ANSI_X3.4-1968" }, { "ASCII", "ANSI_X3.4-1968" }, { "ISO646-US", "ANSI_X3.4-1968" },
    { "US-ASCII", "ANSI_X3.4-1968" }, { "US", "ANSI_X3.4-1968" }, { "IBM367", "ANSI_X3.4-1968" },
    { "CP367", "ANSI_X3.4-1968" }, { "CSASCII", "ANSI_X3.4-1968" }, { "OSF00010020", "ANSI_X3.4-1968" },
};

static int canon_index(const char *name)
{
    for (int i = 0; i < NUNI; i++)
        if (!strcmp(uni_names[i], name))
            return i;
    for (int i = 0; i < NTAB; i++)
        if (!strcmp(tab_cs[i].name, name))
            return NUNI + i;
    return -1;
}

// 動きの指紋（いくつかの文字を書き、いくつかのバイト列を読む）。別名が同じ符号を指すことを確かめる
static void fingerprint(const char *name, char *buf, size_t size)
{
    static const uint32_t probe[] = { 'A', '\\', '~', 0xE9, 0xA5, 0x20AC, 0x65E5, 0xFF76, 0x1F600, 0x203E };
    size_t len = 0;
    iconv_t w = iconv_open(name, "UCS-4LE");
    if (w == (iconv_t)-1) {
        snprintf(buf, size, "cannot open");
        return;
    }
    for (size_t i = 0; i < sizeof probe / sizeof *probe; i++) {
        uint8_t o[16];
        char *ip = (char *)&probe[i], *op = (char *)o;
        size_t il = 4, ol = sizeof o;
        size_t r = iconv(w, &ip, &il, &op, &ol);
        len += (size_t)snprintf(buf + len, size - len, "%d:", r == (size_t)-1 ? -1 : (int)(op - (char *)o));
        for (uint8_t *p = o; p < (uint8_t *)op; p++)
            len += (size_t)snprintf(buf + len, size - len, "%02x", *p);
        len += (size_t)snprintf(buf + len, size - len, ",");
    }
    iconv_close(w);
    iconv_t r = open_or_die("UCS-4LE", name);
    static const char *const in[] = { "\xff\xfe\x41\x00\x00\x00", "\x00\x00\xfe\xff\x00\x41", "\x5c\x7e\x82\xa0\xa4\xa2" };
    for (size_t i = 0; i < 3; i++) {
        uint32_t o[8];
        int n = to_ucs(r, (const uint8_t *)in[i], 6, o, 8);
        len += (size_t)snprintf(buf + len, size - len, "[%d", n);
        for (int k = 0; k < n; k++)
            len += (size_t)snprintf(buf + len, size - len, " %x", o[k]);
        len += (size_t)snprintf(buf + len, size - len, "]");
    }
    iconv_close(r);
}

// ---- 名前の別名 ----
struct alias {
    char name[48];
    int idx;
};
static struct alias aliases[1024];
static int naliases;

static void add_alias(const char *name, int idx)
{
    for (int i = 0; i < naliases; i++)
        if (!strcmp(aliases[i].name, name)) {
            if (aliases[i].idx != idx) {
                fprintf(stderr, "gen_iconv: alias %s for two charsets\n", name);
                exit(1);
            }
            return;
        }
    snprintf(aliases[naliases].name, sizeof aliases[0].name, "%s", name);
    aliases[naliases++].idx = idx;
}

static void read_modules(const char *path)
{
    FILE *f = fopen(path, "r");
    if (!f)
        return;
    char line[512];
    while (fgets(line, sizeof line, f)) {
        char a[128], b[128];
        if (sscanf(line, "alias %127s %127s", a, b) != 2)
            continue;
        char *s = strstr(a, "//"), *t = strstr(b, "//");
        if (!s || !t || s[2] || t[2])
            continue;
        *s = *t = 0;
        int idx = canon_index(b);
        if (idx >= 0)
            add_alias(a, idx);
    }
    fclose(f);
}

static int cmp_alias(const void *a, const void *b)
{
    return strcmp(((const struct alias *)a)->name, ((const struct alias *)b)->name);
}

// ---- 表 ----
static uint16_t jis0208[94 * 94], jis0212[94 * 94];
static uint32_t ucs[0x1000000 / 4];     // 作業用

// 表の符号の「決まった作り方」（iconv.c の tab_base と同じ）
static const uint16_t *sb_high;
static uint32_t base_decode(int type, uint32_t code, int len)
{
    if (len == 1) {
        if (code < 0x80)
            return code;
        if (type == T_SB)
            return sb_high[code - 0x80] ? sb_high[code - 0x80] : NONE;
        if ((type == T_SJIS || type == T_CP932) && code >= 0xA1 && code <= 0xDF)
            return 0xFF61 + code - 0xA1;
        return NONE;
    }
    if ((type == T_SJIS || type == T_CP932) && len == 2) {
        unsigned s1 = code >> 8, s2 = code & 0xFF, r, c;
        if (type == T_CP932 && s1 >= 0xF0 && s1 <= 0xF9 && ((s2 >= 0x40 && s2 <= 0x7E) || (s2 >= 0x80 && s2 <= 0xFC)))
            return 0xE000 + (s1 - 0xF0) * 188 + (s2 < 0x80 ? s2 - 0x40 : s2 - 0x41);
        unsigned b1 = s1 < 0xA0 ? s1 - 0x81 : s1 - 0xC1;
        if (s2 >= 0x40 && s2 <= 0x7E) {
            r = b1 * 2;
            c = s2 - 0x40;
        } else if (s2 >= 0x80 && s2 <= 0x9E) {
            r = b1 * 2;
            c = s2 - 0x41;
        } else if (s2 >= 0x9F && s2 <= 0xFC) {
            r = b1 * 2 + 1;
            c = s2 - 0x9F;
        } else
            return NONE;
        if (r >= 94)
            return NONE;
        return jis0208[r * 94 + c] ? jis0208[r * 94 + c] : NONE;
    }
    if (type == T_EUC && len == 2) {
        unsigned c1 = code >> 8, c2 = code & 0xFF;
        if (c1 == 0x8E)
            return c2 >= 0xA1 && c2 <= 0xDF ? 0xFF61 + c2 - 0xA1 : NONE;
        if (c1 >= 0xA1 && c1 <= 0xFE && c2 >= 0xA1 && c2 <= 0xFE)
            return jis0208[(c1 - 0xA1) * 94 + c2 - 0xA1] ? jis0208[(c1 - 0xA1) * 94 + c2 - 0xA1] : NONE;
        return NONE;
    }
    if (type == T_EUC && len == 3) {
        unsigned c2 = (code >> 8) & 0xFF, c3 = code & 0xFF;
        if ((code >> 16) == 0x8F && c2 >= 0xA1 && c2 <= 0xFE && c3 >= 0xA1 && c3 <= 0xFE)
            return jis0212[(c2 - 0xA1) * 94 + c3 - 0xA1] ? jis0212[(c2 - 0xA1) * 94 + c3 - 0xA1] : NONE;
        return NONE;
    }
    return NONE;
}

struct pair {
    uint32_t a, b;
};
static int cmp_pair(const void *x, const void *y)
{
    const struct pair *p = x, *q = y;
    return p->a < q->a ? -1 : p->a > q->a ? 1 : p->b < q->b ? -1 : p->b > q->b;
}

static void emit_u16(const char *name, const uint16_t *t, int n)
{
    printf("static const uint16_t %s[%d] = {", name, n);
    for (int i = 0; i < n; i++)
        printf("%s0x%04x,", i % 12 ? " " : "\n    ", t[i]);
    printf("\n};\n");
}

static void emit_pairs(const char *name, const struct pair *p, int n)
{
    printf("static const struct ic_pair %s[%d] = {", name, n ? n : 1);
    for (int i = 0; i < n; i++)
        printf("%s{0x%x, 0x%x},", i % 4 ? " " : "\n    ", p[i].a, p[i].b);
    if (!n)
        printf(" {0, 0}");
    printf("\n};\n");
}

int main(void)
{
    // JIS X 0208・0212（EUC-JP の 2 バイト・0x8F の 3 バイト）
    iconv_t euc = open_or_die("UCS-4LE", "EUC-JP");
    for (int r = 0; r < 94; r++)
        for (int c = 0; c < 94; c++) {
            uint8_t b[3] = { (uint8_t)(0xA1 + r), (uint8_t)(0xA1 + c) };
            uint32_t u[4];
            jis0208[r * 94 + c] = to_ucs(euc, b, 2, u, 4) == 1 && u[0] < 0x10000 ? (uint16_t)u[0] : 0;
            uint8_t b3[3] = { 0x8F, (uint8_t)(0xA1 + r), (uint8_t)(0xA1 + c) };
            jis0212[r * 94 + c] = to_ucs(euc, b3, 3, u, 4) == 1 && u[0] < 0x10000 ? (uint16_t)u[0] : 0;
        }
    iconv_close(euc);

    printf("// lib/iconv/iconv.c の表。tools/gen_iconv.c が Pi 5 の glibc の iconv から作った（手で直さない）\n");
    printf("struct ic_pair { uint32_t a, b; };\n");
    emit_u16("jis0208", jis0208, 94 * 94);
    emit_u16("jis0212", jis0212, 94 * 94);

    static uint16_t high[NTAB][128];
    for (int t = 0; t < NTAB; t++) {
        const char *name = tab_cs[t].name;
        int type = tab_cs[t].type;
        iconv_t rd = open_or_die("UCS-4LE", name), wr = open_or_die(name, "UCS-4LE");
        uint8_t cls[256], inc2[256] = {0};
        // 1 バイトの種類: [b] だけで読めるか（0 = 誤り、1 = 1 バイト）、続きが要るか（2・3）
        for (int b = 0; b < 256; b++) {
            uint8_t in[3] = { (uint8_t)b, 0xA1, 0xA1 };
            uint32_t u[4];
            int n = to_ucs(rd, in, 1, u, 4);
            if (n == 1 || n == -1)
                cls[b] = 1;
            else if (n == -2)
                cls[b] = (type == T_EUC && b == 0x8F) ? 3 : 2;
            else {
                fprintf(stderr, "gen_iconv: %s: byte %02x gives %d\n", name, b, n);
                return 1;
            }
            if (type == T_SB) {
                if (b < 0x80 && !(n == 1 && u[0] == (uint32_t)b)) {
                    fprintf(stderr, "gen_iconv: %s: byte %02x is not ASCII\n", name, b);
                    return 1;
                }
                if (b >= 0x80)
                    high[t][b - 0x80] = n == 1 ? (uint16_t)u[0] : 0;
                if (b >= 0x80 && n == 1 && (u[0] == 0 || u[0] > 0xFFFF)) {
                    fprintf(stderr, "gen_iconv: %s: byte %02x -> %x\n", name, b, u[0]);
                    return 1;
                }
            }
            // 3 バイトの頭: [b, c] で切れたときに INVAL（続きを待つ）か ILSEQ か
            if (cls[b] == 3)
                for (int c = 0; c < 256; c++) {
                    uint8_t in2[2] = { (uint8_t)b, (uint8_t)c };
                    inc2[c] = to_ucs(rd, in2, 2, u, 4) == -2;
                }
        }
        sb_high = high[t];
        // 読む: 決まった作り方と glibc が違うものを例外に。読める符号を順に並べ、書く表のもとにする
        static struct pair dexc[70000], eexc[70000], rev[200000];
        int nd = 0, ne = 0, nr = 0;
        for (int b = 0; b < 256; b++) {
            int len = cls[b] == 0 ? 1 : cls[b];
            int count = len == 1 ? 1 : len == 2 ? 256 : 65536;
            for (int k = 0; k < count; k++) {
                uint32_t code = len == 1 ? (uint32_t)b : len == 2 ? (uint32_t)(b << 8 | k) : (uint32_t)(b << 16 | k);
                uint8_t in[3] = { (uint8_t)b, (uint8_t)(len == 2 ? k : k >> 8), (uint8_t)k };
                uint32_t u[4];
                int n = to_ucs(rd, in, (size_t)len, u, 4);
                uint32_t want = n == 1 ? u[0] : NONE;
                if (n == -2 || n > 1) {
                    fprintf(stderr, "gen_iconv: %s: %x gives %d\n", name, code, n);
                    return 1;
                }
                if (want != NONE && want > 0xFFFF) {
                    fprintf(stderr, "gen_iconv: %s: %x -> %x (beyond BMP)\n", name, code, want);
                    return 1;
                }
                if (base_decode(type, code, len) != want)
                    dexc[nd++] = (struct pair){ code, want };
                if (want != NONE)
                    rev[nr++] = (struct pair){ want, code };
            }
        }
        // 書く: 読む表を逆にしたもの（同じ文字なら、小さい符号）と glibc が違うものを例外に
        qsort(rev, (size_t)nr, sizeof *rev, cmp_pair);
        int ri = 0;
        for (uint32_t u = 0; u <= 0x10FFFF; u++) {
            if (u >= 0xD800 && u <= 0xDFFF)
                continue;
            while (ri < nr && rev[ri].a < u)
                ri++;
            uint32_t mine = ri < nr && rev[ri].a == u ? rev[ri].b : NONE;
            uint8_t o[16];
            int n = from_ucs(wr, u, o);
            uint32_t want = NONE;
            if (n > 0 && n <= 3) {
                want = 0;
                for (int k = 0; k < n; k++)
                    want = want << 8 | o[k];
            } else if (n > 3) {
                fprintf(stderr, "gen_iconv: %s: U+%x -> %d bytes\n", name, u, n);
                return 1;
            }
            // 符号の長さは頭のバイトで決まる（0x00 で始まる 2 バイトはない）ので、値だけで比べてよい
            if (mine != want)
                eexc[ne++] = (struct pair){ u, want };
        }
        iconv_close(rd);
        iconv_close(wr);
        char nm[64];
        printf("// %s: 読む例外 %d、書く例外 %d\n", name, nd, ne);
        snprintf(nm, sizeof nm, "dexc_%d", t);
        emit_pairs(nm, dexc, nd);
        snprintf(nm, sizeof nm, "eexc_%d", t);
        emit_pairs(nm, eexc, ne);
        printf("static const uint8_t cls_%d[256] = {", t);
        for (int b = 0; b < 256; b++)
            printf("%s%d,", b % 32 ? "" : "\n    ", cls[b]);
        printf("\n};\n");
        if (type == T_EUC) {
            printf("static const uint8_t inc2_%d[256] = {", t);
            for (int b = 0; b < 256; b++)
                printf("%s%d,", b % 32 ? "" : "\n    ", inc2[b]);
            printf("\n};\n");
        }
        fprintf(stderr, "%s: decode exceptions %d, encode exceptions %d\n", name, nd, ne);
        (void)nd;
    }
    printf("static const uint16_t sb_high[%d][128] = {\n", NTAB);
    for (int t = 0; t < NTAB; t++) {
        printf("    {");
        for (int i = 0; i < 128; i++)
            printf("%s0x%04x,", i % 12 ? " " : "\n        ", high[t][i]);
        printf("\n    },\n");
    }
    printf("};\n");
    printf("#define IC_NTAB %d\n#define IC_NUNI %d\n", NTAB, NUNI);
    printf("static const struct ic_tab ic_tabs[IC_NTAB] = {\n");
    for (int t = 0; t < NTAB; t++) {
        char inc[16] = "nullptr";
        if (tab_cs[t].type == T_EUC)
            snprintf(inc, sizeof inc, "inc2_%d", t);
        printf("    { %d, sb_high[%d], cls_%d, %s, dexc_%d, sizeof dexc_%d / sizeof *dexc_%d, eexc_%d, sizeof eexc_%d / sizeof *eexc_%d },\n",
               tab_cs[t].type, t, t, inc, t, t, t, t, t, t);
    }
    printf("};\n");

    // 名前（正式な名前と別名）。glibc と同じく、大文字にしてから引く
    for (int i = 0; i < NUNI; i++)
        add_alias(uni_names[i], i);
    for (int i = 0; i < NTAB; i++)
        add_alias(tab_cs[i].name, NUNI + i);
    read_modules("/usr/lib/aarch64-linux-gnu/gconv/gconv-modules");
    read_modules("/usr/lib/aarch64-linux-gnu/gconv/gconv-modules.d/gconv-modules-extra.conf");
    for (size_t i = 0; i < sizeof builtin / sizeof *builtin; i++)
        add_alias(builtin[i].alias, canon_index(builtin[i].canon));
    // 確かめる: どの名前も glibc で開け、正式な名前と同じ動きをする
    for (int i = 0; i < naliases; i++) {
        int idx = aliases[i].idx;
        const char *canon = idx < NUNI ? uni_names[idx] : tab_cs[idx - NUNI].name;
        char f1[1024], f2[1024];
        fingerprint(aliases[i].name, f1, sizeof f1);
        fingerprint(canon, f2, sizeof f2);
        if (strcmp(f1, f2)) {
            fprintf(stderr, "gen_iconv: %s is not the same as %s\n  %s\n  %s\n", aliases[i].name, canon, f1, f2);
            return 1;
        }
    }
    qsort(aliases, (size_t)naliases, sizeof *aliases, cmp_alias);
    printf("static const struct ic_name { const char *name; uint8_t idx; } ic_names[%d] = {\n", naliases);
    for (int i = 0; i < naliases; i++)
        printf("    { \"%s\", %d },\n", aliases[i].name, aliases[i].idx);
    printf("};\n");
    fprintf(stderr, "names %d\n", naliases);
    (void)ucs;
    return 0;
}
