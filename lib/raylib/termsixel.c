// 絵を Sixel の文字の列に直す（termscreen.c から）
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "termscreen_int.h"
#include <string.h>

// ---- Sixel ----
//
// 縦 6 点の帯ごとに、使う色の数だけ「どの点に打つか」の列を並べる。1 文字が縦 6 点（? に 6 ビットを足した文字）で、
// !n は次の文字の n 回の繰り返し、$ は帯の頭へ戻る、- は次の帯へ

static inline char *put_number(char *o, int n)      // 0〜9999。sprintf は、色の数 × 帯の数だけ呼ぶと時間の 1 割になる
{
    if (n >= 1000)
        *o++ = '0' + n / 1000;
    if (n >= 100)
        *o++ = '0' + n / 100 % 10;
    if (n >= 10)
        *o++ = '0' + n / 10 % 10;
    *o++ = '0' + n % 10;
    return o;
}

static inline char *put_run(char *o, int bits, int n)
{
    if (n > 3) {
        *o++ = '!';
        o = put_number(o, n);
        n = 1;
    }
    for (; n > 0; n--)
        *o++ = '?' + bits;
    return o;
}

void band_add(Band *b, const uint8_t *q, int w, int y)
{
    if (b->rows && (q == b->row[b->rows - 1] || !memcmp(q, b->row[b->rows - 1], w))) {
        b->dots[b->rows - 1] |= 1 << y;
    } else {
        b->row[b->rows] = q;
        b->dots[b->rows++] = 1 << y;
    }
}

// もう塗った点（列ごとに 6 ビット）の、列 from〜to - 1 の和。後ろに 8 バイトの余りが要る
static inline int painted(const uint8_t *done, int from, int to)
{
    uint64_t v = 0;
    for (; to - from > 8; from += 8)
        v |= load8(done + from);
    v |= load8(done + from) << (8 - (to - from)) * 8;
    v |= v >> 32;
    v |= v >> 16;
    return (v | v >> 8) & 63;
}

// 色ごとの列を書く。後に書いた色が上に塗られるので、広い色から書き、まだ塗っていない（= 後で別の色が塗る）所は、その色で
// 塗り続ける。細かい模様でも列が長く続き、送る量が 2〜3 割減る
static void write_colors(Text *t, int w, const uint8_t *map, const Dot *e, const int *pos, const int head[256])
{
    static const uint8_t pop[64] = {0, 1, 1, 2, 1, 2, 2, 3, 1, 2, 2, 3, 2, 3, 3, 4, 1, 2, 2, 3, 2, 3, 3, 4, 2, 3, 3, 4, 3, 4, 4, 5,
                                    1, 2, 2, 3, 2, 3, 3, 4, 2, 3, 3, 4, 3, 4, 4, 5, 2, 3, 3, 4, 3, 4, 4, 5, 3, 4, 4, 5, 4, 5, 5, 6};
    int order[256], area[256], runs[256], n = 0;
    uint8_t done[4096 + 8];
    memset(done, 0, w + 8);
    for (int c = 0; c < 256; c++) {
        if (head[c] < 0)
            continue;
        int sum = 0, many = 0, k = n++;
        for (int i = head[c]; i >= 0; i = e[i].next)
            sum += e[i].len * pop[e[i].bits], many++;
        for (; k > 0 && area[k - 1] < sum; k--)
            area[k] = area[k - 1], order[k] = order[k - 1], runs[k] = runs[k - 1];
        area[k] = sum, order[k] = c, runs[k] = many;
    }
    t->len = 0;
    for (int o = 0; o < n; o++) {
        int c = order[o], at = 0;
        char *start = room(t, runs[o] * 16 + 8), *p = start;        // 1 つは、長くても !1234?!1234~
        if (o)
            *p++ = '$';
        *p++ = '#';
        p = put_number(p, map ? map[c] : c);
        for (int i = head[c]; i >= 0;) {
            int from = e[i].x, to = from + e[i].len, bits = e[i].bits, banned = painted(done, from, to);     // banned: もう塗った行
            for (i = e[i].next; i >= 0; i = e[i].next) {
                int x = e[i].x, more = bits | e[i].bits;
                if (more & (banned | (x > to ? done[to] : 0)))
                    break;
                int end = x + e[i].len, ban = banned | painted(done, to, end);
                if (more & ban)
                    break;
                to = end, bits = more, banned = ban;
            }
            if (pos)
                from = pos[from], to = pos[to];
            p = put_run(p, 0, from - at);
            p = put_run(p, bits, to - from);
            at = to;
        }
        t->len += p - start;
        if (o + 1 < n)
            for (int i = head[c]; i >= 0; i = e[i].next) {
                uint8_t *d = done + e[i].x;
                for (int k = e[i].len, bits = e[i].bits; k > 0; k--)
                    *d++ |= bits;
            }
    }
}

// w 列の帯を Sixel に。map: 番号の読み替え（なければ NULL）、pos: 列 → 出す点の位置（横に広げるとき。なければ NULL）
void encode_band(Text *t, const Band *band, int w, const uint8_t *map, Dot *e, const int *pos)
{
    int head[256], tail[256], n = 0, rows = band->rows;
    const uint8_t *const *row = band->row;
    const uint8_t *dots = band->dots;
    memset(head, -1, sizeof(head));
    for (int x = 0, start = 0; x < w;) {
        if (x > 0) {                                        // 左どなりと同じ列は、8 列ずつまとめて飛ばす
            int same = 0;
            for (; x + same + 8 <= w; same += 8) {
                uint64_t diff = 0;
                for (int k = 0; k < rows; k++)
                    diff |= load8(row[k] + x + same) ^ load8(row[k] + x + same - 1);
                if (diff) {
                    for (; !(diff & 255); diff >>= 8)       // 下のバイトが左の点
                        same++;
                    break;
                }
            }
            if (same) {
                for (int i = start; i < n; i++)
                    e[i].len += same;
                x += same;
                if (x == w)
                    break;
            }
        }
        start = n;
        for (int k = 0; k < rows; k++) {
            int c = row[k][x];
            if (head[c] >= 0 && tail[c] >= start) {
                e[tail[c]].bits |= dots[k];
                continue;
            }
            e[n] = (Dot){.x = x, .bits = dots[k], .len = 1, .next = -1};
            if (head[c] < 0)
                head[c] = n;
            else
                e[tail[c]].next = n;
            tail[c] = n++;
        }
        x++;
    }
    write_colors(t, w, map, e, pos, head);
}
