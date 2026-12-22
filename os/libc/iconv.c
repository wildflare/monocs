// iconv（POSIX）。2026-12-18。glibc と同じ動き（名前と別名、誤りのときの位置と errno、BOM、ISO-2022-JP）。
// picolibc の iconv は使わない（名前の多く（SJIS・UTF-16LE・WINDOWS-1252 など）を受け付けず、ISO-2022-JP がなく、
// 誤りのときの残りの数も glibc と違った）。picolibc より先にリンクされる。
// 符号: Unicode の仲間（UTF-8・UTF-16・UCS-2・UTF-32・UCS-4・WCHAR_T・UNICODE）、ASCII、ISO-8859-1〜16（12 を
// 除く）、CP1250〜1254・1256・1257、KOI8-R・U、IBM437・850・866、SJIS・CP932・EUC-JP・ISO-2022-JP。
// 表と別名は iconv_table.h（tools/gen_iconv.c が glibc から作る）。glibc と比べる: tools/libc/test_iconv.sh。
// glibc と違うところ: //TRANSLIT は書けない文字を「?」にするだけ（glibc はロケールの表で「€」を「EUR」などに）。
// 中国語・韓国語の符号、CP1255・CP1258（glibc では文字を組み合わせる）、UTF-7 はない。
#include <errno.h>
#include <iconv.h>
#include <langinfo.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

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
// 順番は tools/gen_iconv.c の uni_names と同じ
enum {
    C_UTF8, C_UTF16, C_UTF16LE, C_UTF16BE, C_UCS2, C_UCS2LE, C_UCS2BE, C_UNICODE,
    C_UTF32, C_UTF32LE, C_UTF32BE, C_UCS4, C_UCS4LE, C_WCHAR, C_ASCII, C_2022JP,
};
_Static_assert(IC_NUNI == C_2022JP + 1, "tools/gen_iconv.c の uni_names と合わせる");

#define NONE    0xFFFFFFFFu

// ISO-2022-JP の文字の集まり
enum { SET_ASCII, SET_ROMAN, SET_JIS };

struct ic {
    uint8_t from, to;
    uint8_t ignore, translit;
    uint8_t dec_checked;        // BOM を調べたか（UTF-16・UTF-32・UNICODE。初めの状態に戻すと調べ直す）
    uint8_t dec_swap;           // BE の BOM を見た（glibc と同じく、一度見たら戻さない）
    uint8_t enc_bom;            // BOM を書いたか
    uint8_t dec_set, enc_set;   // ISO-2022-JP の今の集まり
    uint8_t nochar;             // decode が、文字のないバイトを読んだ: 1 = エスケープの列、2 = BOM
    struct ic_pair *rev;        // 書く表（文字 → 符号。文字の順）
    uint32_t nrev;
};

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
static int parse_name(const char *s, uint8_t *ignore, uint8_t *translit)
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
static bool build_rev(struct ic *cd)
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

static uint32_t rev_find(const struct ic *cd, uint32_t u)
{
    uint32_t r = pair_find(cd->rev, cd->nrev, u);
    return r == NONE - 1 ? NONE : r;
}

// ---- 読む: in の頭の 1 文字。戻り値: 読んだバイト数（*u に文字。文字がなければ cd->nochar）、-1 = 誤り、
// -2 = 途中で切れた。値は glibc の中の形と同じく 32 ビットのまま（UTF-8 は 0x7FFFFFFF まで、WCHAR_T は何でも）----
static uint32_t get16(const uint8_t *p, bool le) { return le ? (uint32_t)(p[0] | p[1] << 8) : (uint32_t)(p[0] << 8 | p[1]); }
static uint32_t get32(const uint8_t *p, bool le)
{
    return le ? (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24
              : (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | (uint32_t)p[3];
}

static int dec_utf8(const uint8_t *p, size_t n, uint32_t *u)
{
    uint32_t c = p[0];
    int cnt;
    if (c < 0x80) {
        *u = c;
        return 1;
    }
    if (c >= 0xC2 && c < 0xE0) {
        cnt = 2;
        c &= 0x1F;
    } else if ((c & 0xF0) == 0xE0) {
        cnt = 3;
        c &= 0x0F;
    } else if ((c & 0xF8) == 0xF0) {
        cnt = 4;
        c &= 0x07;
    } else if ((c & 0xFC) == 0xF8) {    // 5・6 バイトの形も頭としては読み、読み終えてから誤りにする（glibc と同じ）
        cnt = 5;
        c &= 0x03;
    } else if ((c & 0xFE) == 0xFC) {
        cnt = 6;
        c &= 0x01;
    } else
        return -1;
    if (n < (size_t)cnt) {
        // 足りない。ここまでの続きのバイトが正しければ、続きを待つ（glibc と同じ）
        for (size_t i = 1; i < n; i++)
            if ((p[i] & 0xC0) != 0x80)
                return -1;
        return -2;
    }
    for (int i = 1; i < cnt; i++) {
        if ((p[i] & 0xC0) != 0x80)
            return -1;
        c = c << 6 | (p[i] & 0x3F);
    }
    static const uint32_t min[] = { 0, 0, 0x80, 0x800, 0x10000, 0x200000, 0x4000000 };
    if (c < min[cnt] || (c >= 0xD800 && c <= 0xDFFF))
        return -1;
    *u = c;
    return cnt;
}

static int dec_2022(struct ic *cd, const uint8_t *p, size_t n, uint32_t *u)
{
    uint32_t c = p[0];
    if (c == 0x1B) {
        if (n < 3)
            return -2;
        int set = -1;
        if (p[1] == '(' && p[2] == 'B')
            set = SET_ASCII;
        else if (p[1] == '(' && p[2] == 'J')
            set = SET_ROMAN;
        else if (p[1] == '$' && (p[2] == '@' || p[2] == 'B'))
            set = SET_JIS;
        if (set >= 0) {
            cd->dec_set = (uint8_t)set;
            cd->nochar = 1;
            return 3;
        }
    }
    if (c >= 0x80)
        return -1;
    if (cd->dec_set == SET_ASCII || c < 0x21 || c == 0x7F) {
        *u = c;
        return 1;
    }
    if (cd->dec_set == SET_ROMAN) {
        *u = c == 0x5C ? 0xA5 : c == 0x7E ? 0x203E : c;
        return 1;
    }
    if (n < 2)
        return -2;
    uint32_t c2 = p[1];
    if (c2 < 0x21 || c2 > 0x7E || !jis0208[(c - 0x21) * 94 + c2 - 0x21])
        return -1;
    *u = jis0208[(c - 0x21) * 94 + c2 - 0x21];
    return 2;
}

static int decode(struct ic *cd, const uint8_t *p, size_t n, uint32_t *u)
{
    int f = cd->from;
    switch (f) {
    case C_UTF8:
        return dec_utf8(p, n, u);
    case C_ASCII:
        if (p[0] >= 0x80)
            return -1;
        *u = p[0];
        return 1;
    case C_2022JP:
        return dec_2022(cd, p, n, u);
    case C_UTF16: case C_UTF16LE: case C_UTF16BE:
    case C_UCS2: case C_UCS2LE: case C_UCS2BE: case C_UNICODE: {
        if (n < 2)
            return -2;
        bool le = f == C_UTF16LE || f == C_UCS2LE || f == C_UCS2;
        if (f == C_UTF16 || f == C_UNICODE) {
            // glibc: BOM がなければ LE。BE の BOM を見たら、その後はずっと BE
            if (!cd->dec_checked) {
                uint32_t b = get16(p, false);
                cd->dec_checked = 1;
                if (b == 0xFEFF)
                    cd->dec_swap = 1;
                if (b == 0xFEFF || b == 0xFFFE) {
                    cd->nochar = 2;
                    return 2;
                }
            }
            le = !cd->dec_swap;
        }
        uint32_t c = get16(p, le);
        if (c >= 0xD800 && c <= 0xDFFF) {
            if (f != C_UTF16 && f != C_UTF16LE && f != C_UTF16BE)
                return -1;
            if (c >= 0xDC00)
                return -1;
            if (n < 4)
                return -2;
            uint32_t c2 = get16(p + 2, le);
            if (c2 < 0xDC00 || c2 > 0xDFFF)
                return -1;
            *u = 0x10000 + ((c - 0xD800) << 10) + (c2 - 0xDC00);
            return 4;
        }
        *u = c;
        return 2;
    }
    case C_UTF32: case C_UTF32LE: case C_UTF32BE: case C_UCS4: case C_UCS4LE: case C_WCHAR: {
        if (n < 4)
            return -2;
        bool le = f == C_UTF32LE || f == C_UCS4LE || f == C_WCHAR;
        if (f == C_UTF32) {
            if (!cd->dec_checked) {
                uint32_t b = get32(p, false);
                cd->dec_checked = 1;
                if (b == 0xFEFF)
                    cd->dec_swap = 1;
                if (b == 0xFEFF || b == 0xFFFE0000) {
                    cd->nochar = 2;
                    return 4;
                }
            }
            le = !cd->dec_swap;
        }
        uint32_t c = get32(p, le);
        // UTF-32 は Unicode の範囲だけ。UCS-4 は glibc の中の形と同じく 0x7FFFFFFF まで（代用の値も通す）、
        // WCHAR_T は何も調べない
        bool utf32 = f == C_UTF32 || f == C_UTF32LE || f == C_UTF32BE;
        if (utf32 ? c > 0x10FFFF || (c >= 0xD800 && c <= 0xDFFF) : f != C_WCHAR && c > 0x7FFFFFFF)
            return -1;
        *u = c;
        return 4;
    }
    default: {
        const struct ic_tab *t = tab_of(f);
        int len = t->cls[p[0]] ? t->cls[p[0]] : 1;
        if (n < (size_t)len) {
            if (len == 3 && n == 2 && !t->inc2[p[1]])
                return -1;
            return -2;
        }
        uint32_t code = p[0];
        for (int i = 1; i < len; i++)
            code = code << 8 | p[i];
        uint32_t c = tab_decode(t, code, len);
        if (c == NONE)
            return -1;
        *u = c;
        return len;
    }
    }
}

// ---- 書く: 1 文字を o に。戻り値: バイト数、-1 = この符号では書けない ----
static int put16(uint8_t *o, uint32_t c, bool le)
{
    o[le ? 0 : 1] = (uint8_t)c;
    o[le ? 1 : 0] = (uint8_t)(c >> 8);
    return 2;
}
static int put32(uint8_t *o, uint32_t c, bool le)
{
    for (int i = 0; i < 4; i++)
        o[le ? i : 3 - i] = (uint8_t)(c >> (8 * i));
    return 4;
}

static int enc_2022(struct ic *cd, uint32_t u, uint8_t *o)
{
    int n = 0;
    // まず今の集まりで
    if (cd->enc_set == SET_ASCII && u < 0x80) {
        o[0] = (uint8_t)u;
        return 1;
    }
    if (cd->enc_set == SET_ROMAN) {
        uint32_t b = u == 0xA5 ? 0x5C : u == 0x203E ? 0x7E : (u < 0x80 && u != 0x5C && u != 0x7E) ? u : NONE;
        if (b != NONE && b > 0x20 && b < 0x80) {
            o[0] = (uint8_t)b;
            return 1;
        }
    }
    if (cd->enc_set == SET_JIS) {
        uint32_t code = rev_find(cd, u);
        if (code != NONE) {
            o[0] = (uint8_t)(code >> 8);
            o[1] = (uint8_t)code;
            return 2;
        }
    }
    // 切り替える: ASCII、JIS X 0201 のローマ字、JIS X 0208 の順
    if (u < 0x80) {
        memcpy(o, "\x1b(B", 3);
        o[3] = (uint8_t)u;
        cd->enc_set = SET_ASCII;
        return 4;
    }
    if (u == 0xA5 || u == 0x203E) {
        memcpy(o, "\x1b(J", 3);
        o[3] = u == 0xA5 ? 0x5C : 0x7E;
        cd->enc_set = SET_ROMAN;
        return 4;
    }
    uint32_t code = rev_find(cd, u);
    if (code == NONE)
        return -1;
    memcpy(o, "\x1b$B", 3);
    n = 3;
    o[n++] = (uint8_t)(code >> 8);
    o[n++] = (uint8_t)code;
    cd->enc_set = SET_JIS;
    return n;
}

static int encode(struct ic *cd, uint32_t u, uint8_t *o)
{
    int t = cd->to, n = 0;
    switch (t) {
    case C_UTF8:
        if ((u >= 0xD800 && u <= 0xDFFF) || u > 0x7FFFFFFF)
            return -1;
        if (u < 0x80) {
            o[0] = (uint8_t)u;
            return 1;
        }
        int cnt = u < 0x800 ? 2 : u < 0x10000 ? 3 : u < 0x200000 ? 4 : u < 0x4000000 ? 5 : 6;
        for (int i = cnt - 1; i > 0; i--) {
            o[i] = (uint8_t)(0x80 | (u & 0x3F));
            u >>= 6;
        }
        o[0] = (uint8_t)((0xFF00 >> cnt) | u);
        return cnt;
    case C_ASCII:
        if (u >= 0x80)
            return -1;
        o[0] = (uint8_t)u;
        return 1;
    case C_2022JP:
        return enc_2022(cd, u, o);
    case C_UTF16: case C_UTF16LE: case C_UTF16BE:
    case C_UCS2: case C_UCS2LE: case C_UCS2BE: case C_UNICODE: {
        bool le = t != C_UTF16BE && t != C_UCS2BE;
        bool sur = t == C_UTF16 || t == C_UTF16LE || t == C_UTF16BE;
        if ((u >= 0xD800 && u <= 0xDFFF) || u > (sur ? 0x10FFFFu : 0xFFFFu))
            return -1;
        if (u >= 0x10000) {
            n += put16(o + n, 0xD800 + ((u - 0x10000) >> 10), le);
            return n + put16(o + n, 0xDC00 + ((u - 0x10000) & 0x3FF), le);
        }
        return n + put16(o + n, u, le);
    }
    case C_UTF32: case C_UTF32LE: case C_UTF32BE: case C_UCS4: case C_UCS4LE: case C_WCHAR: {
        bool le = t == C_UTF32 || t == C_UTF32LE || t == C_UCS4LE || t == C_WCHAR;
        bool utf32 = t == C_UTF32 || t == C_UTF32LE || t == C_UTF32BE;
        if (utf32 && (u > 0x10FFFF || (u >= 0xD800 && u <= 0xDFFF)))
            return -1;      // UCS-4・WCHAR_T はそのまま写す（glibc と同じ）
        return n + put32(o + n, u, le);
    }
    default: {
        const struct ic_tab *tb = tab_of(t);
        uint32_t code = pair_find(tb->eexc, tb->neexc, u);
        if (code == NONE - 1)
            code = rev_find(cd, u);
        if (code == NONE)
            return -1;
        if (code > 0xFFFF)
            o[n++] = (uint8_t)(code >> 16);
        if (code > 0xFF)
            o[n++] = (uint8_t)(code >> 8);
        o[n++] = (uint8_t)code;
        return n;
    }
    }
}

static size_t min_out(int t)
{
    switch (t) {
    case C_UTF16: case C_UTF16LE: case C_UTF16BE: case C_UCS2: case C_UCS2LE: case C_UCS2BE: case C_UNICODE:
        return 2;
    case C_UTF32: case C_UTF32LE: case C_UTF32BE: case C_UCS4: case C_UCS4LE: case C_WCHAR:
        return 4;
    default:
        return 1;
    }
}

// ---- POSIX の関数 ----
iconv_t iconv_open(const char *tocode, const char *fromcode)
{
    uint8_t ignore = 0, translit = 0, dummy = 0;
    int to = tocode ? parse_name(tocode, &ignore, &translit) : -1;
    int from = fromcode ? parse_name(fromcode, &ignore, &dummy) : -1;
    if (to < 0 || from < 0 || (to == C_WCHAR && from == C_WCHAR)) {     // glibc も WCHAR_T どうしは開けない
        errno = EINVAL;
        return (iconv_t)-1;
    }
    struct ic *cd = calloc(1, sizeof *cd);
    if (!cd)
        return (iconv_t)-1;
    cd->from = (uint8_t)from;
    cd->to = (uint8_t)to;
    cd->ignore = ignore;
    cd->translit = translit;
    if ((to >= IC_NUNI || to == C_2022JP) && !build_rev(cd)) {
        free(cd);
        errno = ENOMEM;
        return (iconv_t)-1;
    }
    return (iconv_t)cd;
}

int iconv_close(iconv_t h)
{
    struct ic *cd = (struct ic *)h;
    if (!cd || h == (iconv_t)-1) {
        errno = EBADF;
        return -1;
    }
    free(cd->rev);
    free(cd);
    return 0;
}

// 初めの状態に戻す。書く先があれば、戻すための列（ISO-2022-JP の ESC ( B）を書く
static size_t reset_state(struct ic *cd, char **outbuf, size_t *outleft)
{
    if (outbuf && *outbuf && cd->to == C_2022JP && cd->enc_set != SET_ASCII) {
        if (*outleft < 3) {
            errno = E2BIG;
            return (size_t)-1;
        }
        memcpy(*outbuf, "\x1b(B", 3);
        *outbuf += 3;
        *outleft -= 3;
    }
    cd->dec_checked = cd->enc_bom = 0;
    cd->dec_set = cd->enc_set = SET_ASCII;
    return 0;
}

// 文字 u を書けるかを調べる前に要る、出力の空き: その符号の最も短い文字。EUC-JP は ASCII 以外なら 2 バイト
// （glibc と同じ）
static size_t need_out(const struct ic *cd, uint32_t u)
{
    size_t n = min_out(cd->to);
    bool two = cd->to == C_2022JP && cd->enc_set == SET_JIS;
    if (cd->to >= IC_NUNI && ic_tabs[cd->to - IC_NUNI].type == T_EUC)
        two = u >= 0x80 && u != 0xA5 && u != 0x203E;
    return two && n < 2 ? 2 : n;
}

size_t iconv(iconv_t h, char **restrict inbuf, size_t *restrict inleft, char **restrict outbuf, size_t *restrict outleft)
{
    struct ic *cd = (struct ic *)h;
    if (!cd || h == (iconv_t)-1) {
        errno = EBADF;
        return (size_t)-1;
    }
    if (!inbuf || !*inbuf) {
        return reset_state(cd, outbuf, outleft);
    }
    const uint8_t *in = (const uint8_t *)*inbuf;
    size_t il = *inleft;
    uint8_t *out = (uint8_t *)*outbuf;
    size_t ol = *outleft;
    size_t irreversible = 0;
    int err = 0;
    bool skipped = false;
    // glibc は 2 段（読む → 中の形 → 書く）で変換し、2 段目で止まると、入力の位置は「2 段目が受け取った最後の
    // 文字の後」になる。そのため、書けなかった（誤り・出力がいっぱい）ときは、最後に書けた（か //IGNORE で
    // 飛ばした）文字の後まで戻る。その間のエスケープの列も読まなかったことにする（BOM は 1 段目で読み終える）
    const uint8_t *ok_in = in;
    size_t ok_il = il;
    uint8_t ok_set = cd->dec_set, ok_checked = cd->dec_checked;
#define ROLLBACK(e) do { err = (e); in = ok_in; il = ok_il; cd->dec_set = ok_set; cd->dec_checked = ok_checked; } while (0)
#define COMMIT() do { ok_in = in; ok_il = il; ok_set = cd->dec_set; ok_checked = cd->dec_checked; } while (0)
    bool bom_out = cd->to == C_UTF16 || cd->to == C_UNICODE || cd->to == C_UTF32;
    while (il > 0) {
        uint32_t u = 0;
        bool bom_in = (cd->from == C_UTF16 || cd->from == C_UNICODE || cd->from == C_UTF32) && !cd->dec_checked;
        if (cd->to == C_WCHAR && ol < 4 && !bom_in) {
            // WCHAR_T へは glibc も 1 段で変換し、読む前に出力の空きを調べる（エスケープの列だけが残っていても）
            err = E2BIG;
            break;
        }
        cd->nochar = 0;
        int r = decode(cd, in, il, &u);
        if (r == -2) {
            err = EINVAL;
            break;
        }
        if (r == -1) {
            if (cd->ignore) {
                in++;
                il--;
                skipped = true;
                COMMIT();
                continue;
            }
            err = EILSEQ;
            break;
        }
        in += r;
        il -= (size_t)r;
        if (cd->nochar) {
            if (cd->nochar == 2)
                COMMIT();
            continue;
        }
        // BOM を書く符号は、初めの文字の前に書く（後の文字が書けなくても）
        if (bom_out && !cd->enc_bom) {
            size_t bl = cd->to == C_UTF32 ? 4 : 2;
            if (ol < bl) {
                ROLLBACK(E2BIG);
                break;
            }
            memcpy(out, cd->to == C_UTF32 ? "\xff\xfe\0\0" : "\xff\xfe", bl);
            out += bl;
            ol -= bl;
            cd->enc_bom = 1;
        }
        if (ol < need_out(cd, u)) {
            ROLLBACK(E2BIG);
            break;
        }
        uint8_t tmp[16];
        uint8_t save_set = cd->enc_set;
        int n = encode(cd, u, tmp);
        if (n < 0 && u >= 0xE0000 && u <= 0xE007F && cd->to != C_2022JP) {
            // 言語タグ（U+E0000〜E007F）は、書けない符号では黙って捨てる（glibc と同じ。ISO-2022-JP は誤り）
            COMMIT();
            continue;
        }
        if (n < 0 && cd->translit) {
            n = encode(cd, '?', tmp);
            if (n >= 0)
                irreversible++;
        }
        if (n < 0) {
            if (cd->ignore) {
                skipped = true;
                COMMIT();
                continue;
            }
            ROLLBACK(EILSEQ);
            break;
        }
        if ((size_t)n > ol) {
            // ISO-2022-JP は、切り替えのエスケープの列だけ先に書いてから止まる（glibc と同じ）
            if (cd->to == C_2022JP && tmp[0] == 0x1B && ol >= 3) {
                memcpy(out, tmp, 3);
                out += 3;
                ol -= 3;
            } else
                cd->enc_set = save_set;
            ROLLBACK(E2BIG);
            break;
        }
        memcpy(out, tmp, (size_t)n);
        out += n;
        ol -= (size_t)n;
        COMMIT();
    }
#undef ROLLBACK
#undef COMMIT
    *inbuf = (char *)in;
    *inleft = il;
    *outbuf = (char *)out;
    *outleft = ol;
    if (!err && skipped)
        err = EILSEQ;
    if (err) {
        errno = err;
        return (size_t)-1;
    }
    return irreversible;
}
