// iconv: 符号の名前（別名）と、表で変換する符号（ISO-8859・CP125x・KOI8・SJIS・EUC-JP など）。表 iconv_table.h は
// tools/gen_iconv.c が glibc から作る

#include <langinfo.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "iconv_int.h"

struct ic_pair;
struct ic_tab {
    uint8_t type;                   // T_SB・T_SJIS・T_EUC・T_CP932
    const uint16_t *high;           // 1 バイトの符号の 0x80〜0xFF（0 = ない）
    const uint8_t *cls;             // バイトの種類: 1 = 1 バイト、2・3 = その長さの頭
    const uint8_t *inc2;            // 3 バイトの頭の後で切れたとき、2 つ目のバイトで続きを待つ（1）か誤り（0）か
    const struct ic_pair *dexc;     // 読む例外（符号 → 文字。NONE は読めない）。符号の順
    uint16_t ndexc;
    const struct ic_pair *eexc;     // 書く例外（文字 → 符号。NONE は書けない）。文字の順
    uint16_t neexc;
};
#include "iconv_table.h"

enum { T_SB, T_SJIS, T_EUC, T_CP932 };
_Static_assert(IC_NUNI == C_2022JP + 1, "tools/gen_iconv.c の uni_names と合わせる");

#ifdef ICONV_LINUX_TEST
static const char *codeset(void) { return nl_langinfo(CODESET); }
#else
char *app_nl_langinfo(nl_item item);    // os/libc/posix.c（アプリのロケール）
static const char *codeset(void) { return app_nl_langinfo(CODESET); }
#endif

// ---- 名前 ----
static int find_name(const char *s, size_t len)
{
    char up[48];
    while (len && s[len - 1] == '/')  // 終わりの「/」は除く（glibc と同じ。「UTF-8/」も開ける）
        len--;
    if (len >= sizeof up)
        return -1;
    for (size_t i = 0; i < len; i++)
        up[i] = s[i] >= 'a' && s[i] <= 'z' ? (char)(s[i] - 32) : s[i];
    up[len] = 0;
    size_t lo = 0, hi = sizeof ic_names / sizeof *ic_names;
    while (lo < hi) {
        size_t mid = (lo + hi) / 2;
        int c = strcmp(ic_names[mid].name, up);
        if (c == 0)
            return ic_names[mid].idx;
        if (c < 0)
            lo = mid + 1;
        else
            hi = mid;
    }
    return -1;
}

// 「名前//TRANSLIT//IGNORE」などを分ける。名前が空なら、今のロケールの符号
int ic_parse_name(const char *s, uint8_t *ignore, uint8_t *translit)
{
    const char *slash = strstr(s, "//");
    size_t len = slash ? (size_t)(slash - s) : strlen(s);
    for (const char *p = slash; p && *p;) {
        while (*p == '/' || *p == ',')
            p++;
        size_t n = strcspn(p, "/,");
        if (n == 6 && !strncasecmp(p, "IGNORE", 6))
            *ignore = 1;
        else if (n == 8 && !strncasecmp(p, "TRANSLIT", 8))
            *translit = 1;
        p += n;
    }
    if (len == 0) {
        const char *cs = codeset();
        return find_name(cs, strlen(cs));
    }
    return find_name(s, len);
}

// ---- 表の符号 ----
static const struct ic_tab *tab_of(int c) { return c >= IC_NUNI ? &ic_tabs[c - IC_NUNI] : nullptr; }

static uint32_t pair_find(const struct ic_pair *p, size_t n, uint32_t key)
{
    size_t lo = 0, hi = n;
    while (lo < hi) {
        size_t mid = (lo + hi) / 2;
        if (p[mid].a == key)
            return p[mid].b;
        if (p[mid].a < key)
            lo = mid + 1;
        else
            hi = mid;
    }
    return NONE - 1;    // 例外にない
}

// 決まった作り方（tools/gen_iconv.c の base_decode と同じ）
static uint32_t tab_base(const struct ic_tab *t, uint32_t code, int len)
{
    if (len == 1) {
        if (code < 0x80)
            return code;
        if (t->type == T_SB)
            return t->high[code - 0x80] ? t->high[code - 0x80] : NONE;
        if ((t->type == T_SJIS || t->type == T_CP932) && code >= 0xA1 && code <= 0xDF)
            return 0xFF61 + code - 0xA1;
        return NONE;
    }
    if ((t->type == T_SJIS || t->type == T_CP932) && len == 2) {
        unsigned s1 = code >> 8, s2 = code & 0xFF, r, c;
        if (t->type == T_CP932 && s1 >= 0xF0 && s1 <= 0xF9 && ((s2 >= 0x40 && s2 <= 0x7E) || (s2 >= 0x80 && s2 <= 0xFC)))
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
    if (t->type == T_EUC && len == 2) {
        unsigned c1 = code >> 8, c2 = code & 0xFF;
        if (c1 == 0x8E)
            return c2 >= 0xA1 && c2 <= 0xDF ? 0xFF61 + c2 - 0xA1 : NONE;
        if (c1 >= 0xA1 && c1 <= 0xFE && c2 >= 0xA1 && c2 <= 0xFE)
            return jis0208[(c1 - 0xA1) * 94 + c2 - 0xA1] ? jis0208[(c1 - 0xA1) * 94 + c2 - 0xA1] : NONE;
        return NONE;
    }
    if (t->type == T_EUC && len == 3) {
        unsigned c2 = (code >> 8) & 0xFF, c3 = code & 0xFF;
        if ((code >> 16) == 0x8F && c2 >= 0xA1 && c2 <= 0xFE && c3 >= 0xA1 && c3 <= 0xFE)
            return jis0212[(c2 - 0xA1) * 94 + c3 - 0xA1] ? jis0212[(c2 - 0xA1) * 94 + c3 - 0xA1] : NONE;
        return NONE;
    }
    return NONE;
}

static uint32_t tab_decode(const struct ic_tab *t, uint32_t code, int len)
{
    uint32_t e = pair_find(t->dexc, t->ndexc, code);
    return e != NONE - 1 ? e : tab_base(t, code, len);
}

static int cmp_pair(const void *x, const void *y)
{
    const struct ic_pair *p = x, *q = y;
    return p->a < q->a ? -1 : p->a > q->a ? 1 : p->b < q->b ? -1 : p->b > q->b;
}

// 書く表: 読める符号をすべて逆にする（同じ文字なら小さい符号）
bool ic_build_rev(struct ic *cd)
{
    const struct ic_tab *t = tab_of(cd->to);
    size_t cap = 0;
    struct ic_pair *rev = nullptr;
    size_t n = 0;
    for (int pass = 0; pass < 2; pass++) {
        n = 0;
        if (cd->to == C_2022JP) {
            for (unsigned i = 0; i < 94 * 94; i++)
                if (jis0208[i]) {
                    if (pass)
                        rev[n] = (struct ic_pair){ jis0208[i], (0x21 + i / 94) << 8 | (0x21 + i % 94) };
                    n++;
                }
        } else {
            for (unsigned b = 0; b < 256; b++) {
                int len = t->cls[b] ? t->cls[b] : 1;
                unsigned count = len == 1 ? 1 : len == 2 ? 256 : 65536;
                for (unsigned k = 0; k < count; k++) {
                    uint32_t code = len == 1 ? b : len == 2 ? (b << 8 | k) : (b << 16 | k);
                    uint32_t u = tab_decode(t, code, len);
                    if (u == NONE)
                        continue;
                    if (pass)
                        rev[n] = (struct ic_pair){ u, code };
                    n++;
                }
            }
        }
        if (!pass) {
            cap = n ? n : 1;
            rev = malloc(cap * sizeof *rev);
            if (!rev)
                return false;
        }
    }
    qsort(rev, n, sizeof *rev, cmp_pair);
    // 同じ文字は最初（小さい符号）だけ残す
    size_t w = 0;
    for (size_t i = 0; i < n; i++)
        if (!w || rev[w - 1].a != rev[i].a)
            rev[w++] = rev[i];
    cd->rev = rev;
    cd->nrev = (uint32_t)w;
    return true;
}

uint32_t ic_rev_find(const struct ic *cd, uint32_t u)
{
    uint32_t r = pair_find(cd->rev, cd->nrev, u);
    return r == NONE - 1 ? NONE : r;
}

uint32_t ic_jis0208(unsigned row, unsigned col)
{
    return jis0208[row * 94 + col];
}

bool ic_tab_is_euc(int c)
{
    return c >= IC_NUNI && ic_tabs[c - IC_NUNI].type == T_EUC;
}

int ic_tab_decode(int c, const uint8_t *p, size_t n, uint32_t *u)
{
    const struct ic_tab *t = tab_of(c);
    int len = t->cls[p[0]] ? t->cls[p[0]] : 1;
    if (n < (size_t)len) {
        if (len == 3 && n == 2 && !t->inc2[p[1]])
            return -1;
        return -2;
    }
    uint32_t code = p[0];
    for (int i = 1; i < len; i++)
        code = code << 8 | p[i];
    uint32_t ch = tab_decode(t, code, len);
    if (ch == NONE)
        return -1;
    *u = ch;
    return len;
}

uint32_t ic_tab_encode(const struct ic *cd, uint32_t u)
{
    const struct ic_tab *t = tab_of(cd->to);
    uint32_t code = pair_find(t->eexc, t->neexc, u);
    return code == NONE - 1 ? ic_rev_find(cd, u) : code;
}
