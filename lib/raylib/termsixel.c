// 絵を Sixel の文字の列に直す（termscreen.c から）
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "termscreen_int.h"
#include <stdatomic.h>
#include <string.h>

// ---- Sixel ----
//
// 縦 6 点の帯ごとに、使う色の数だけ「どの点に打つか」の列を並べる。1 文字が縦 6 点（? に 6 ビットを足した文字）で、
// !n は次の文字の n 回の繰り返し、$ は帯の頭へ戻る、- は次の帯へ
//
// 色ごとに 1 列 1 バイト（6 ビット）の表（plane）を作り、8 列ずつ 64 ビットでまとめて調べる（2026-12-28。前は点を 1 つずつ、
// 色ごとのつながりに登録していて、Quake の絵 1 枚に 2.4 倍かかった）。バイトの並びは、下が左の列（リトルエンディアン）

#define ONES 0x0101010101010101ull
#define save8(p, x) (((Eight *)(p))->v = (x))

#define NUMBERS 8192
static uint64_t number[NUMBERS];    // "!n" の文字と、いちばん上のバイトに文字の数
static uint64_t spread[64];         // 6 ビットを、8 つのバイトに並べたもの
static uint64_t letter[64];         // 6 ビットの文字を、8 つ並べたもの
static atomic_bool ready;

static char *put_number(char *o, int n)             // 0〜9999。sprintf は、色の数 × 帯の数だけ呼ぶと時間の 1 割になる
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

static void make_tables(void)       // いくつかのスレッドが同時に作っても、書くものは同じ
{
    for (int i = 0; i < NUMBERS; i++) {
        char s[8] = "!";
        s[7] = put_number(s + 1, i) - s;
        number[i] = load8(s);
    }
    for (int i = 0; i < 64; i++)
        spread[i] = i * ONES, letter[i] = ('?' + i) * ONES;
    atomic_store_explicit(&ready, true, memory_order_release);
}

// n 列の bits。8 バイトずつ書くので、後ろに余りが要る
static inline __attribute__((always_inline)) char *put_run(char *o, int bits, int n)
{
    uint64_t c = letter[bits];
    if (n <= 3) {
        save8(o, c);
        return o + n;
    }
    for (; n >= NUMBERS; n -= NUMBERS - 1) {
        save8(o, number[NUMBERS - 1]);
        save8(o + 5, c);
        o += 6;
    }
    uint64_t v = number[n];
    save8(o, v);
    o += v >> 56;
    save8(o, c);
    return o + 1;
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

// 1 行を、色ごとの表に。area は色ごとの点の数（weight: この行が何行分か）
static void add_row(const uint8_t *q, int w, int bits, int weight, uint8_t *plane, size_t stride, int area[256])
{
    int x = 0;
    for (; x + 8 <= w; x += 8) {
        uint64_t v = load8(q + x);
        int c = v & 255;
        if (v == c * ONES) {                        // 8 つとも同じ色
            uint8_t *p = plane + c * stride + x;
            save8(p, load8(p) | bits * ONES);
            area[c] += weight * 8;
            continue;
        }
        uint8_t *at = plane + x;
#define ONE(k) c = v >> k * 8 & 255, at[c * stride + k] |= bits, area[c] += weight;
        ONE(0) ONE(1) ONE(2) ONE(3) ONE(4) ONE(5) ONE(6) ONE(7)
#undef ONE
    }
    for (; x < w; x++)
        plane[q[x] * stride + x] |= bits, area[q[x]] += weight;
}

// 列 from〜to - 1 に want を打つ。at は前に書き終えた位置
static inline __attribute__((always_inline)) char *put_dots(char *p, int *at, int from, int to, uint64_t want, const int *pos)
{
    if (pos)
        from = pos[from], to = pos[to];
    p = put_run(p, 0, from - *at);
    p = put_run(p, want & 63, to - from);
    *at = to;
    return p;
}

// 1 つの色の列を書き、その表を 0 に戻して、塗った点を done に足す。まだ塗っていない（= 後で別の色が塗る）所は、続けて塗る
static char *write_color(char *p, int w, uint8_t *plane, uint8_t *done, const int *pos)
{
    int at = 0, from = -1, to = 0;                  // from〜to - 1: 続けて塗っている列
    uint64_t want = 0, ban = 0;                     // その間に打つ行と、もう塗ってある行（どちらも 8 バイトに並べて）
    for (int x = 0; x < w; x += 8) {
        uint64_t b = load8(plane + x), d = load8(done + x);
        if (!b) {
            ban |= d;
            continue;
        }
        save8(plane + x, 0);
        save8(done + x, d | b);
        if (from >= 0) {                            // 8 列とも続けられるか
            uint64_t all = b | b >> 32;
            all |= all >> 16;
            all |= all >> 8;
            all = want | spread[all & 63];
            if (!(all & (ban | d))) {
                want = all, ban |= d, to = x + 8 - __builtin_clzll(b) / 8;
                continue;
            }
        }
        do {                                        // 1 列ずつ
            int s = __builtin_ctzll(b) & 56;
            uint64_t bits = spread[b >> s & 63], upto = (2ull << (s + 7)) - 1;      // upto: この列まで
            if (from >= 0 && !((want | bits) & (ban | (d & upto)))) {
                want |= bits, ban |= d & upto;
            } else {
                if (from >= 0)
                    p = put_dots(p, &at, from, to, want, pos);
                from = x + s / 8, want = bits, ban = d & 255ull << s;
            }
            to = x + s / 8 + 1;
            b &= ~upto, d &= ~upto;
        } while (b);
        ban |= d;
    }
    return put_dots(p, &at, from, to, want, pos);
}

// w 列の帯を Sixel に。map: 番号の読み替え（なければ NULL）、pos: 列 → 出す点の位置（横に広げるとき。なければ NULL）。
// plane は PLANES(w) バイトの 0。終わると 0 に戻っている。使った色には used に印を付ける（1 色 1 ビット）
// 後に書いた色が上に塗られるので、広い色から書く。細かい模様でも列が長く続き、送る量が 2〜3 割減る
void encode_band(Text *t, const Band *band, int w, const uint8_t *map, uint8_t *plane, const int *pos, uint64_t used[4])
{
    static const uint8_t pop[64] = {0, 1, 1, 2, 1, 2, 2, 3, 1, 2, 2, 3, 2, 3, 3, 4, 1, 2, 2, 3, 2, 3, 3, 4, 2, 3, 3, 4, 3, 4, 4, 5,
                                    1, 2, 2, 3, 2, 3, 3, 4, 2, 3, 3, 4, 3, 4, 4, 5, 2, 3, 3, 4, 3, 4, 4, 5, 3, 4, 4, 5, 4, 5, 5, 6};
    if (!atomic_load_explicit(&ready, memory_order_acquire))
        make_tables();
    size_t stride = PLANES(w) / 256;
    int area[256] = {0}, order[256], n = 0, len = 0;
    uint8_t done[4096 + 8];
    memset(done, 0, w + 8);
    for (int k = 0; k < band->rows; k++)
        add_row(band->row[k], w, band->dots[k], pop[band->dots[k]], plane, stride, area);
    for (int c = 0; c < 256; c++) {                 // 広い順（同じなら番号の順）
        if (!area[c])
            continue;
        int key = area[c] << 8 | (255 - c), k = n++;
        for (; k > 0 && order[k - 1] < key; k--)
            order[k] = order[k - 1];
        order[k] = key;
        used[c / 64] |= 1ull << c % 64;
    }
    for (int o = 0; o < n; o++) {
        int c = 255 - (order[o] & 255);
        t->len = len;
        char *start = room(t, (w + 2) * 12 + 32), *p = start;       // 1 列ごとに切れても、!1234?!1234~ まで
        if (o)
            *p++ = '$';
        *p++ = '#';
        p = put_number(p, map ? map[c] : c);
        p = write_color(p, w, plane + c * stride, done, pos);
        len += p - start;
    }
    t->len = len;
}
