// iconv: 1 文字を読む・書く（Unicode の仲間・ASCII・ISO-2022-JP。表の符号は iconv_tab.c）

#include <string.h>
#include "iconv_int.h"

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
    if (c2 < 0x21 || c2 > 0x7E || !(*u = ic_jis0208(c - 0x21, c2 - 0x21)))
        return -1;
    return 2;
}

int ic_decode(struct ic *cd, const uint8_t *p, size_t n, uint32_t *u)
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
    default:
        return ic_tab_decode(f, p, n, u);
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
        uint32_t code = ic_rev_find(cd, u);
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
    uint32_t code = ic_rev_find(cd, u);
    if (code == NONE)
        return -1;
    memcpy(o, "\x1b$B", 3);
    n = 3;
    o[n++] = (uint8_t)(code >> 8);
    o[n++] = (uint8_t)code;
    cd->enc_set = SET_JIS;
    return n;
}

int ic_encode(struct ic *cd, uint32_t u, uint8_t *o)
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
        uint32_t code = ic_tab_encode(cd, u);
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

// 文字 u を書けるかを調べる前に要る、出力の空き: その符号の最も短い文字。EUC-JP は ASCII 以外なら 2 バイト
// （glibc と同じ）
size_t ic_need_out(const struct ic *cd, uint32_t u)
{
    size_t n = min_out(cd->to);
    bool two = cd->to == C_2022JP && cd->enc_set == SET_JIS;
    if (ic_tab_is_euc(cd->to))
        two = u >= 0x80 && u != 0xA5 && u != 0x203E;
    return two && n < 2 ? 2 : n;
}
