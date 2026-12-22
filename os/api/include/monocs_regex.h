// GNU の grep・sed だけの書き方を、regcomp が読む形に直す（どちらも、regcomp より少しゆるい）。
//   char *monocs_gnu_regex(パターン, 長さ, 拡張形か)   （malloc。足りなければ NULL）
// \n と \t は改行とタブ。拡張形の、回数でない { と、前に何もない * は文字。a** は a*。
// \w \s \< \> \b、基本形の \| \+ \?、拡張形の \1 は regcomp がそのまま読む（os/libc/regcomp.c・glibc）
#pragma once
#include <ctype.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

// p[i] の [ から始まるかっこ式の、] の次の位置（閉じていなければ n）
static size_t monocs_bracket_end(const char *p, size_t i, size_t n)
{
    i++;
    if (i < n && p[i] == '^')
        i++;
    if (i < n && p[i] == ']')
        i++;
    while (i < n && p[i] != ']') {
        char k = p[i] == '[' && i + 1 < n ? p[i + 1] : 0;
        i++;
        if (k == ':' || k == '.' || k == '=') {     // [:alpha:] など
            for (i++; i + 1 < n && !(p[i] == k && p[i + 1] == ']'); i++)
                ;
            i += 2;
        }
    }
    return i < n ? i + 1 : n;
}

static char *monocs_gnu_regex(const char *p, size_t n, bool ere)
{
    char *s = malloc(n * 2 + 1);
    if (!s)
        return NULL;
    size_t k = 0;
    bool start = true, star = false;    // 始め・( ・| ・^ のすぐ後か、* のすぐ後か
    for (size_t i = 0; i < n;) {
        char c = p[i], d = i + 1 < n ? p[i + 1] : 0;
        bool was_start = start, was_star = star;
        start = star = false;
        if (c == '[') {
            size_t e = monocs_bracket_end(p, i, n);
            memcpy(s + k, p + i, e - i);
            k += e - i;
            i = e;
        } else if (c == '\\' && d) {
            if (d == 'n' || d == 't') {
                s[k++] = d == 'n' ? '\n' : '\t';
            } else {
                s[k++] = c;
                s[k++] = d;
                start = !ere && (d == '(' || d == '|');
            }
            i += 2;
        } else {
            i++;
            if (c == '*' && was_star) {
                star = true;
                continue;
            }
            if (ere && ((c == '{' && !isdigit((unsigned char)d) && d != ',') || (c == '*' && was_start)))
                s[k++] = '\\';
            else
                star = c == '*' && !was_start;
            s[k++] = c;
            start = c == '^' ? was_start : ere && (c == '(' || c == '|');
        }
    }
    s[k] = '\0';
    return s;
}
