// GNU の正規表現の書き方（grep・sed の基本形と拡張形）を、regcomp（REG_EXTENDED）が読む形に書き直す。
//   char *monocs_to_ere(パターン, 長さ, 拡張形か)   （malloc。足りなければ NULL）
// 基本形では \( \) \{ \} \| \+ \? が記号で、( ) { } | + ? は文字。どちらでも \w \W \s \S \n \t \< \> \b が使える。
// Monocs の regcomp（picolibc）の限り: . と [...] は 1 バイトずつ合う（日本語の 1 文字は 3 バイト）、パターンの中の
// \1 などの後方参照はない（grep は誤りにする）。
// \b は、前が語の文字なら語の終わり、ほかは語の始めとみなす（regcomp に「どちらか」の書き方がないため）。\B はない
#pragma once
#include <ctype.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#ifdef __MONOCS__
#define MONOCS_RE_BOW "[[:<:]]"     // picolibc（Henry Spencer の regex）の書き方
#define MONOCS_RE_EOW "[[:>:]]"
#else
#define MONOCS_RE_BOW "\\<"
#define MONOCS_RE_EOW "\\>"
#endif

struct monocs_ere {
    char *s;
    size_t n;
};

static void monocs_ere_add(struct monocs_ere *b, const char *s, size_t n)
{
    memcpy(b->s + b->n, s, n);
    b->n += n;
    b->s[b->n] = '\0';
}

static void monocs_ere_addc(struct monocs_ere *b, char c)
{
    monocs_ere_add(b, &c, 1);
}

// GNU の BRE（・ERE）を、regcomp の ERE に書き直す
static char *monocs_to_ere(const char *p, size_t n, bool ere)
{
    struct monocs_ere o = {malloc(n * 13 + 16), 0};     // 1 文字がいちばん長くなるのは \W（13 文字）
    if (!o.s)
        return NULL;
    o.s[0] = '\0';
    bool start = true;      // 正規表現・グループ・| の始め（BRE の * はここでは文字）
    for (size_t i = 0; i < n; i++) {
        char c = p[i];
        if (c == '[') {
            // かっこ式はそのまま写す（] が最初なら文字）
            size_t j = i + 1;
            if (j < n && p[j] == '^')
                j++;
            if (j < n && p[j] == ']')
                j++;
            while (j < n && p[j] != ']') {
                if (p[j] == '[' && j + 1 < n && (p[j + 1] == ':' || p[j + 1] == '.' || p[j + 1] == '=')) {
                    char close = p[j + 1];
                    j += 2;
                    while (j + 1 < n && !(p[j] == close && p[j + 1] == ']'))
                        j++;
                    j += 2;
                } else {
                    j++;
                }
            }
            if (j >= n) {
                // 閉じていない [: 最後に \ を置いて regcomp に誤りにさせる（picolibc は [ のまま渡すと落ちる）
                monocs_ere_add(&o, "\\", 1);
                return o.s;
            }
            monocs_ere_add(&o, p + i, j + 1 - i);
            i = j;
            start = false;
            continue;
        }
        if (c == '\\' && i + 1 < n) {
            char d = p[++i];
            switch (d) {
            case 'n': monocs_ere_addc(&o, '\n'); break;
            case 't': monocs_ere_addc(&o, '\t'); break;
            case 'w': monocs_ere_add(&o, "[[:alnum:]_]", 12); break;
            case 'W': monocs_ere_add(&o, "[^[:alnum:]_]", 13); break;
            case 's': monocs_ere_add(&o, "[[:space:]]", 11); break;
            case 'S': monocs_ere_add(&o, "[^[:space:]]", 12); break;
            case '(': case ')': case '{': case '}': case '|': case '+': case '?':
                if (ere) {
                    monocs_ere_addc(&o, '\\');
                    monocs_ere_addc(&o, d);
                } else {
                    monocs_ere_addc(&o, d);    // BRE の \( は ERE の (
                    start = d == '(' || d == '|';
                    continue;
                }
                break;
            case '<': monocs_ere_add(&o, MONOCS_RE_BOW, strlen(MONOCS_RE_BOW)); break;
            case '>': monocs_ere_add(&o, MONOCS_RE_EOW, strlen(MONOCS_RE_EOW)); break;
            case 'b': {
                // 語の始めか終わり: 前が語の文字なら終わり、ほかは始めとみなす
                bool after = i >= 2 && (isalnum((unsigned char)p[i - 2]) || strchr("_])*+?}", p[i - 2])) && !start;
                const char *w = after ? MONOCS_RE_EOW : MONOCS_RE_BOW;
                monocs_ere_add(&o, w, strlen(w));
                break;
            }
            default:
                if (d >= '1' && d <= '9') {
                    monocs_ere_addc(&o, '\\');
                    monocs_ere_addc(&o, d);
                } else if (strchr(".[]*^$\\/&", d) || !isalnum((unsigned char)d)) {
                    monocs_ere_addc(&o, '\\');
                    monocs_ere_addc(&o, d);
                } else {
                    monocs_ere_addc(&o, d);
                }
            }
            start = false;
            continue;
        }
        if (!ere && strchr("(){}|+?", c)) {
            // BRE では文字
            monocs_ere_addc(&o, '\\');
            monocs_ere_addc(&o, c);
            start = false;
            continue;
        }
        if (ere && c == '{' && !(i + 1 < n && (isdigit((unsigned char)p[i + 1]) || p[i + 1] == ','))) {
            monocs_ere_add(&o, "\\{", 2);      // 回数でない { は文字（GNU と同じ）
            start = false;
            continue;
        }
        size_t q = o.n - 1;
        if (ere && !start && strchr("*+?", c) && o.n > 1 && strchr("*+?", o.s[q]) && o.s[q - 1] != '\\') {
            if (o.s[q] != c)
                o.s[q] = '*';       // a+? などの重ねた繰り返しは a* と同じ（picolibc は誤りにする）
            continue;
        }
        if (c == '*' && start) {
            monocs_ere_add(&o, "\\*", 2);
            start = false;
            continue;
        }
        if (!ere && c == '^' && !start) {
            monocs_ere_add(&o, "\\^", 2);
            continue;
        }
        if (!ere && c == '$' && i + 1 < n && !(p[i + 1] == '\\' && i + 2 < n && (p[i + 2] == ')' || p[i + 2] == '|'))) {
            monocs_ere_add(&o, "\\$", 2);
            continue;
        }
        monocs_ere_addc(&o, c);
        start = c == '^' && start;
        if (ere && (c == '(' || c == '|'))
            start = true;
    }
    return o.s;
}
