// iconv の中だけの宣言: iconv.c（POSIX の関数）・iconv_codec.c（1 文字を読む・書く）・iconv_tab.c（名前と表の符号）

#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// 順番は tools/gen_iconv.c の uni_names と同じ
enum {
    C_UTF8, C_UTF16, C_UTF16LE, C_UTF16BE, C_UCS2, C_UCS2LE, C_UCS2BE, C_UNICODE,
    C_UTF32, C_UTF32LE, C_UTF32BE, C_UCS4, C_UCS4LE, C_WCHAR, C_ASCII, C_2022JP,
};
#define IC_NUNI 16      // 表を使わない符号の数（iconv_tab.c が表の番号と合わせる）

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

// ---- iconv_tab.c ----
// 「名前//TRANSLIT//IGNORE」などを分けて、符号の番号（なければ -1）。名前が空なら、今のロケールの符号
int ic_parse_name(const char *s, uint8_t *ignore, uint8_t *translit);
bool ic_build_rev(struct ic *cd);                           // 書く表を作る（cd->rev）。だめなら false
uint32_t ic_rev_find(const struct ic *cd, uint32_t u);      // 文字 → 符号（書く表から）。なければ NONE
uint32_t ic_jis0208(unsigned row, unsigned col);            // 区・点（0 から）→ 文字。なければ 0
int ic_tab_decode(int c, const uint8_t *p, size_t n, uint32_t *u);     // 表の符号 c の 1 文字を読む（ic_decode と同じ戻り値）
uint32_t ic_tab_encode(const struct ic *cd, uint32_t u);    // 表の符号 cd->to で書く（なければ NONE）
bool ic_tab_is_euc(int c);

// ---- iconv_codec.c ----
int ic_decode(struct ic *cd, const uint8_t *p, size_t n, uint32_t *u);
int ic_encode(struct ic *cd, uint32_t u, uint8_t *o);
size_t ic_need_out(const struct ic *cd, uint32_t u);
