// 画面から文字をコピーする: 選んだ範囲を、折り返す前の文に戻す
//   飾り（余白、見出しの印と線、引用の線、表の枠。NOCOPY の文字）は除き、折り返した行はつなぐ。
//   コードのタブはタブに、表の列の区切りもタブにする（表計算ソフトに貼れる）
#include "mdv.h"
#include <stdlib.h>

static bool is_code(const Line *l)
{
    return l->n > l->prefix && (l->ch[l->prefix].attr & COLOR_MASK) == C_BLOCK;
}

static bool is_item(const Line *l)      // 一覧の印のある行。印もコピーする
{
    for (int i = 0; i < l->prefix; i++)
        if (l->ch[i].c != ' ' && !(l->ch[i].attr & NOCOPY))
            return true;
    return false;
}

static bool before(Spot a, Spot b) { return a.y < b.y || (a.y == b.y && a.i < b.i); }

Range range_of(Spot a, Spot b)          // 2 つの文字の間。どちらの文字も入る
{
    Range r = before(b, a) ? (Range){b, a} : (Range){a, b};
    r.to.i++;
    return r;
}

// 行 y の、範囲に入る文字（*from から *to の手前まで）。なければ false
bool range_on(const Doc *d, Range r, int y, int *from, int *to)
{
    if (y < r.from.y || y > r.to.y || y >= d->nline)
        return false;
    const Line *l = &d->line[y];
    int a = y == r.from.y ? r.from.i : 0, b = y == r.to.y ? r.to.i : l->n, least = is_item(l) ? 0 : l->prefix;
    *from = a > least ? a : least;
    *to = b < l->n ? b : l->n;
    return *from < *to;
}

static bool is_frame(const Line *l)     // 飾りだけの行（見出しの下の線、表の横の線、画像）
{
    if (l->n == l->prefix || is_code(l))
        return l->image >= 0;
    for (int i = l->prefix; i < l->n; i++)
        if (!(l->ch[i].attr & NOCOPY) && !(l->image >= 0 && l->ch[i].c == ' '))
            return false;
    return true;
}

char *range_text(const Doc *d, Range r, size_t *len)
{
    size_t room = 1, n = 0;
    for (int y = r.from.y; y <= r.to.y && y < d->nline; y++)
        room += d->line[y].n * 4 + 1;
    char *s = malloc(room);
    for (int y = r.from.y; y <= r.to.y && y < d->nline; y++) {
        const Line *l = &d->line[y], *last = y > r.from.y ? l - 1 : nullptr;
        if (is_frame(l))
            continue;
        if (last && !last->more)
            n += n > 0 ? (s[n] = '\n', 1) : 0;          // 頭の空の行は、入れない
        else if (last && last->more == MORE_SPACE && n)
            s[n++] = ' ';
        int a, b;
        if (!range_on(d, r, y, &a, &b))
            continue;
        for (; a < b; a++) {
            if (l->ch[a].attr & TAB)
                s[n++] = '\t';
            else if (!(l->ch[a].attr & NOCOPY))
                n += utf8_put(s + n, l->ch[a].c);
        }
    }
    while (n && s[n - 1] == '\n')
        n--;
    s[n] = '\0';
    *len = n;
    return s;
}

// 行 y のあるコードのかたまりの全部。コードでなければ false
bool code_range(const Doc *d, int y, Range *r)
{
    if (y >= d->nline || !is_code(&d->line[y]))
        return false;
    int a = y, b = y;
    while (a > 0 && !is_item(&d->line[a]) && is_code(&d->line[a - 1]))
        a--;
    while (b + 1 < d->nline && is_code(&d->line[b + 1]) && !is_item(&d->line[b + 1]))
        b++;
    *r = (Range){{a, d->line[a].prefix}, {b, d->line[b].n}};
    return true;
}
