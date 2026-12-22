// regcomp・regexec の中だけの宣言（regcomp.c・regparse.c・regexec.c）。しくみは regcomp.c の頭
#pragma once
#include <ctype.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <wctype.h>
#include <regex.h>          // picolibc のものは size_t を先に要る

#define MAGIC       0x52454758
#define BAD_BYTE    0x200000        // UTF-8 として正しくないバイト（この値 + バイト）
#define NO_CHAR     (-1)

// ---- 文字 ----

// p（end の手前）の 1 文字。長さは *len
static inline int32_t re_decode(const char *p, const char *end, int *len)
{
    const unsigned char *s = (const unsigned char *)p;
    unsigned c = s[0];
    *len = 1;
    if (c < 0x80)
        return (int32_t)c;
    int n = c >= 0xF0 && c < 0xF5 ? 4 : c >= 0xE0 && c < 0xF0 ? 3 : c >= 0xC2 && c < 0xE0 ? 2 : 0;
    if (n == 0 || end - p < n)
        return (int32_t)(BAD_BYTE + c);
    int32_t v = (int32_t)(c & (0x7Fu >> n));
    for (int i = 1; i < n; i++) {
        if ((s[i] & 0xC0) != 0x80)
            return (int32_t)(BAD_BYTE + c);
        v = v << 6 | (s[i] & 0x3F);
    }
    if ((n == 3 && (v < 0x800 || (v >= 0xD800 && v < 0xE000))) || (n == 4 && (v < 0x10000 || v > 0x10FFFF)))
        return (int32_t)(BAD_BYTE + c);
    *len = n;
    return v;
}

static inline bool re_valid(int32_t c)
{
    return c >= 0 && c < BAD_BYTE;
}

static inline int32_t re_fold(int32_t c)
{
    if (c < 0x80)
        return c >= 'A' && c <= 'Z' ? c + 32 : c;
    return re_valid(c) ? (int32_t)towlower((wint_t)c) : c;
}

static inline bool re_is_word(int32_t c)
{
    if (c < 0x80)
        return c >= 0 && (isalnum((int)c) || c == '_');
    return re_valid(c) && iswalnum((wint_t)c);
}

// ---- [...] ----

typedef struct {
    int32_t lo, hi;
} Range;

typedef struct {
    Range *r;
    int nr, cap;
    unsigned mask;          // 文字の種類（classes の番号のビット）
    bool word;              // \w・\W の _ も
    bool neg;
    uint32_t ascii[4];      // 0x80 より小さい文字は、先に調べておいた答え（neg・大文字小文字・改行も済み）
} Set;

bool re_set_has(const Set *s, int32_t c, bool icase);

// ---- 命令 ----

enum { I_CHAR, I_ANY, I_SET, I_SPLIT, I_JMP, I_SAVE, I_ASSERT, I_BACKREF, I_MARK, I_LOOP, I_MATCH };
enum { A_BOL, A_EOL, A_BOW, A_EOW, A_WORDB, A_NWORDB, A_BUF_START, A_BUF_END };

typedef struct {
    int op;
    int32_t x, y;           // CHAR: 文字、SET: 番号、SPLIT: 行き先 2 つ（x が先）、JMP: x、SAVE: 場所の番号、
} Inst;                     // MARK・LOOP: 覚えの番号 x（LOOP は y へ戻るか次へ。空の 1 回の後は戻らない）

struct re_guts {
    int flags;
    Inst *in;
    int n, cap;
    Set *sets;
    int nsets;
    int nsub, nmarks;
    bool *looped;           // かっこの番号ごとに、繰り返しの中にあるか
    int loops;              // emit の途中の、繰り返しの深さ
    bool backref;
    bool anchored;          // 必ず行の頭の ^ から始まる
    bool skip;              // first が使える（空の文字列に合わない）
    int only;               // 最初のバイトが 1 種類なら、それ（memchr で探す）。なければ -1
    uint32_t first[8];
    char *prefix;           // 必ずこの文字列で始まる（2 バイトより長いときだけ）
    size_t nprefix;
    bool literal;           // prefix がパターンのすべて
    int *follow, *follow_at;    // 命令 pc から進んだ先の、文字を読む命令の並び: follow[follow_at[pc]] から、-1 まで。
                                // 途中に assert がある・並びが長すぎるなら、follow_at[pc] が -1（add でたどる）
    int dots;               // 頭の .* の . の番号（なければ -1）
};

// ---- 木（regparse.c） ----

enum { N_EMPTY, N_INST, N_GROUP, N_CAT, N_ALT, N_REPEAT };

typedef struct Node {
    int kind;
    Inst in;                    // N_INST
    int group;                  // N_GROUP
    int min, max;               // N_REPEAT（max が -1 なら限りなし）
    struct Node *child, *next;  // 子の並び
    struct Node *all;           // 片付け用
} Node;

typedef struct {
    const char *p, *end;
    bool ere;
    int err, depth;
    unsigned closed;            // 閉じた ( の番号（後方参照できるもの）
    struct re_guts *g;
    Node *nodes;
} Parser;

Node *re_parse(Parser *P);                          // 選択（|）の並び。誤りなら NULL で、P->err
Node *re_parse_literal(Parser *P);                  // そのままの文字列（REG_NOSPEC）
