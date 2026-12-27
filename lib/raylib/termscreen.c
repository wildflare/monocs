// 端末を、絵の出る 1 枚の画面として使う
//
// 出すほう: 絵を端末の 1 文字の大きさのます目に分け、前に出したものと違うますだけを、四角にまとめて送る。
//   Sixel の出る端末には本物の点で、なければ「▀」の文字の前と後ろの色で（1 文字で縦 2 点）。
//   絵を 1 枚送るたびに ESC [ 5 n と聞き、答えの来ていない絵が 3 枚（WAITING_MAX）になったら、次を送らずに待つ
//   （先に送り続けると、絵が端末の側にたまってキーに遅れて動く）。
// 受けるほう（キー・マウス）は termkeys.c。
// 環境変数 RAYLIB_TERMINAL（sixel・blocks・none）で出し方を決められる（端末でない所へも出す。試験用）
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "termscreen_int.h"
#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

static enum { NONE, SIXEL, BLOCKS } mode;
static struct termios saved;

TermState term;

int64_t term_now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000LL + t.tv_nsec / 1000000;
}

// ---- 送るもの ----

typedef struct { char *p; int len, cap; } Text;
static Text out;

static char *room(Text *t, int n)
{
    if (t->len + n > t->cap) {
        t->cap = (t->len + n) * 2;
        t->p = realloc(t->p, t->cap);
        if (!t->p)
            abort();
    }
    return t->p + t->len;
}

void term_put(const char *s)
{
    int n = strlen(s);
    memcpy(room(&out, n), s, n);
    out.len += n;
}

#define putf(...) (room(&out, 80), out.len += snprintf(out.p + out.len, 80, __VA_ARGS__))

void term_send(void)
{
    for (int at = 0; at < out.len;) {
        ssize_t n = write(1, out.p + at, out.len - at);
        if (n > 0)
            at += n;
        else if (errno != EINTR && errno != EAGAIN)
            break;
        else if (errno == EAGAIN)
            poll(&(struct pollfd){.fd = 1, .events = POLLOUT}, 1, 100);
    }
    out.len = 0;
}

// ---- 絵の置き場所 ----

static uint32_t *shown;                     // 端末に出ている絵（0xBBGGRR）
static bool all_dirty;
static bool *dirty;                          // 変わったます（tw × th 個）
static int cut_x[4097], cut_y[4097];      // 縮めるとき: 出す点 i は、もとの絵の [cut[i], cut[i + 1])

static void place(int w, int h)             // もとの絵が w×h のときの置き場所を決める
{
    // Sixel は縦 6 点ずつの帯で、はみ出した帯が画面のいちばん下を越えると、端末は画面を送ってしまう。6 点空けておく
    double full_w = term.cols * term.cell_w, full_h = term.rows * term.cell_h - (mode == SIXEL ? 6 : 0);
    double s = full_w / w < full_h / h ? full_w / w : full_h / h;
    s = s > 1 ? 1 : s;
    term.tile_w = mode == SIXEL ? term.cell_w : 1;
    term.tile_h = mode == SIXEL ? term.cell_h : 2;
    term.pic_w = w * s * term.tile_w / term.cell_w + 0.001;
    term.pic_h = h * s * term.tile_h / term.cell_h + 0.001;
    term.pic_w = term.pic_w < 1 ? 1 : term.pic_w > 4096 ? 4096 : term.pic_w;
    term.pic_h = term.pic_h < 1 ? 1 : term.pic_h > 4096 ? 4096 : term.pic_h;
    term.pic_x = (term.cols - (term.pic_w + term.tile_w - 1) / term.tile_w) / 2;
    term.pic_y = (term.rows - (term.pic_h + term.tile_h - 1) / term.tile_h) / 2;
    term.src_w = w;
    term.src_h = h;
    for (int i = 0; i <= term.pic_w; i++)
        cut_x[i] = (int64_t)i * w / term.pic_w;
    for (int i = 0; i <= term.pic_h; i++)
        cut_y[i] = (int64_t)i * h / term.pic_h;
    free(shown);
    shown = malloc(term.pic_w * term.pic_h * sizeof(*shown));
    free(dirty);
    dirty = malloc(term.cols * term.rows);
    all_dirty = true;
}

void term_size(int *w, int *h)
{
    *w = term.cols * term.cell_w;
    *h = term.rows * term.cell_h - (mode == SIXEL ? 6 : 0);
}

// 1 ますの幅の点 x〜x + w - 1 を、もとの絵の行 rows（出す 1 行に重なる n 行）から新しくする。変わったか
static bool update_run(uint32_t *to, const uint32_t *p, int j0, int j1, int x, int w)
{
    uint32_t diff = 0;
    if (term.pic_w == term.src_w && term.pic_h == term.src_h) {
        const uint32_t *q = p + (size_t)(term.src_h - 1 - j0) * term.src_w;
        for (int e = x + w; x < e; x++) {
            uint32_t c = q[x] & 0xFFFFFF;
            diff |= c ^ to[x];
            to[x] = c;
        }
        return diff;
    }
    for (int e = x + w; x < e; x++) {                       // 縮めるときは、重なる点の平均
        uint32_t r = 0, g = 0, b = 0, n = 0;
        for (int j = j0; j < j1; j++) {
            const uint32_t *q = p + (size_t)(term.src_h - 1 - j) * term.src_w;
            for (int i = cut_x[x]; i < cut_x[x + 1]; i++, n++) {
                r += q[i] & 255;
                g += q[i] >> 8 & 255;
                b += q[i] >> 16 & 255;
            }
        }
        uint32_t c = r / n | g / n << 8 | b / n << 16;
        diff |= c ^ to[x];
        to[x] = c;
    }
    return diff;
}

// 新しい絵を shown に写し、変わったますに印を付ける。rows は、もとの絵の行ごとの描かれた所（1 ビットが 1 << shift 点）
static void update(const uint32_t *p, const uint64_t *rows, int shift, int tw, int th)
{
    static uint64_t tile[4096];                             // ますに重なるビット
    for (int x = 0; x < tw; x++) {
        int a = x * term.tile_w, b = a + term.tile_w;
        a = cut_x[a] >> shift;
        b = (cut_x[b < term.pic_w ? b : term.pic_w] - 1) >> shift;
        tile[x] = ~0ull << a & ~0ull >> (63 - b);
    }
    int touched = 0;
    for (int y = 0; y < term.src_h; y++)
        touched += rows[y] != 0;
    memset(dirty, all_dirty, tw * th);
#pragma omp parallel for schedule(dynamic, 1) if (all_dirty || touched * term.src_w > 60000)
    for (int ty = 0; ty < th; ty++) {
        for (int y = ty * term.tile_h; y < (ty + 1) * term.tile_h && y < term.pic_h; y++) {
            uint64_t m = all_dirty ? ~0ull : 0;
            for (int j = cut_y[y]; j < cut_y[y + 1]; j++)
                m |= rows[term.src_h - 1 - j];
            for (int tx = 0; m && tx < tw; tx++) {
                if (!(m & tile[tx]))
                    continue;
                int x = tx * term.tile_w, w = term.pic_w - x < term.tile_w ? term.pic_w - x : term.tile_w;
                if (update_run(shown + (size_t)y * term.pic_w, p, cut_y[y], cut_y[y + 1], x, w))
                    dirty[ty * tw + tx] = true;
            }
        }
    }
}

typedef struct __attribute__((packed, may_alias)) { uint64_t v; } Eight;
#define load8(p) (((const Eight *)(p))->v)      // そろっていない番地から 8 バイト

// ---- 色を 256 色までに ----

#define SLOTS 1024

typedef struct {
    uint32_t color[256];                    // 0xBBGGRR
    int n;
    uint32_t key[SLOTS];                    // 色 + 1（0 は空き）
    uint8_t index[SLOTS];
} Palette;

static int find_color(Palette *p, uint32_t c)       // なければ足す。いっぱいなら -1
{
    unsigned h = (c * 0x9E3779B1u) >> 22;
    for (; p->key[h]; h = (h + 1) % SLOTS)
        if (p->key[h] == c + 1)
            return p->index[h];
    if (p->n == 256)
        return -1;
    p->key[h] = c + 1;
    p->index[h] = p->n;
    p->color[p->n] = c;
    return p->n++;
}

static uint32_t round_color(uint32_t c, int bits)   // 上の bits だけにして、下は同じ並びで埋める（白は白のまま）
{
    uint32_t mask = (0xFF00 >> bits & 0xFF) * 0x010101;
    c &= mask;
    return c | (c >> bits & ~mask & 0xFFFFFF);
}

// 四角の中の色に番号を付けて idx に。そのままで入らなければ、似た色をまとめ、それでも多ければ決まった 252 色を点々に混ぜる
// x0・y0 から w×h の点の色を表に入れ、番号を idx に。256 色を超えたら false
static bool index_colors(Palette *p, uint8_t *idx, int x0, int y0, int w, int h, int bits)
{
    uint32_t last = ~0u;
    int at = 0;
    p->n = 0;
    memset(p->key, 0, sizeof(p->key));
    for (int y = 0; y < h; y++) {
        const uint32_t *q = shown + (size_t)(y0 + y) * term.pic_w + x0;
        uint8_t *d = idx + (size_t)y * w;
        if (y > 0 && !memcmp(q, q - term.pic_w, w * sizeof(*q))) {     // 絵を縦に広げて出すとき、同じ行が続く
            memcpy(d, d - w, w);
            continue;
        }
        for (int x = 0, e; x < w; x = e) {
            if (q[x] != last) {
                last = q[x];
                at = find_color(p, bits == 8 ? last : round_color(last, bits));
                if (at < 0)
                    return false;
            }
            uint64_t two = last | (uint64_t)last << 32;
            for (e = x + 1; e + 2 <= w && load8(q + e) == two;)
                e += 2;
            while (e < w && q[e] == last)
                e++;
            if (e - x < 16)
                for (int i = x; i < e; i++)
                    d[i] = at;
            else
                memset(d + x, at, e - x);
        }
    }
    return true;
}

#define PARTS 3
static uint8_t part_map[PARTS][256];        // 分担した表の番号 → まとめた表の番号

// 大きな四角を PARTS に分け（1 つが rows 行。帯の 6 行の倍数）、色を別々に選んでからまとめる。入りきらなければ false
static bool pick_in_parts(Palette *p, uint8_t *idx, int x0, int y0, int w, int h, int rows, int bits)
{
    static Palette part[PARTS];
    bool ok[PARTS];
#pragma omp parallel for
    for (int i = 0; i < PARTS; i++) {
        int y = i * rows, n = h - y < rows ? h - y : rows;
        ok[i] = index_colors(&part[i], idx + (size_t)y * w, x0, y0 + y, w, n, bits);
    }
    p->n = 0;
    memset(p->key, 0, sizeof(p->key));
    for (int i = 0; i < PARTS; i++) {
        for (int c = 0; ok[i] && c < part[i].n; c++) {
            int at = find_color(p, part[i].color[c]);
            if (at < 0)
                return false;
            part_map[i][c] = at;
        }
        if (!ok[i])
            return false;
    }
    return true;
}

// 四角の色を選ぶ。part_map で番号を読み替えるなら true（rows は 1 つの分担の行の数）
static bool pick_colors(Palette *p, uint8_t *idx, int x0, int y0, int w, int h, int rows)
{
    static const uint8_t bayer[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};
    for (int bits = 8; bits >= 4; bits -= bits == 8 ? 2 : 1) {
        if (w * h > 40000 ? pick_in_parts(p, idx, x0, y0, w, h, rows, bits) : index_colors(p, idx, x0, y0, w, h, bits))
            return w * h > 40000;
    }
    p->n = 252;
    for (int i = 0; i < 252; i++)
        p->color[i] = i / 42 * 51 | (i / 6 % 7 * 255 / 6) << 8 | (i % 6 * 51) << 16;
#pragma omp parallel for if (w * h > 40000)
    for (int y = 0; y < h; y++) {
        const uint32_t *q = shown + (size_t)(y0 + y) * term.pic_w + x0;
        for (int x = 0; x < w; x++) {
            int t = bayer[(y0 + y) & 3][(x0 + x) & 3] * 16 + 8;
            int r = ((q[x] & 255) * 5 + t) >> 8, g = ((q[x] >> 8 & 255) * 6 + t) >> 8, b = ((q[x] >> 16 & 255) * 5 + t) >> 8;
            idx[(size_t)y * w + x] = r * 42 + g * 6 + b;
        }
    }
    return false;
}

// ---- Sixel ----
//
// 縦 6 点の帯ごとに、使う色の数だけ「どの点に打つか」の列を並べる。1 文字が縦 6 点（? に 6 ビットを足した文字）で、
// !n は次の文字の n 回の繰り返し、$ は帯の頭へ戻る、- は次の帯へ

static char *put_number(char *o, int n)     // sprintf は、色の数 × 帯の数だけ呼ぶと時間の 1 割になる
{
    char d[12];
    int k = 0;
    do
        d[k++] = '0' + n % 10;
    while (n /= 10);
    while (k)
        *o++ = d[--k];
    return o;
}

static char *put_run(char *o, int bits, int n)
{
    if (n > 3) {
        *o++ = '!';
        o = put_number(o, n);
        n = 1;
    }
    while (n-- > 0)
        *o++ = '?' + bits;
    return o;
}

typedef struct { int16_t x, bits, len; int next; } Dot;        // 色ごとに、x の順のつながり（len は同じ形が続く列の数）

typedef struct {                                            // 帯の中の違う行だけと、その行の点（同じ行が続くのは 1 つに）
    const uint8_t *row[6];
    uint8_t dots[6];
    int rows;
} Band;

static void band_add(Band *b, const uint8_t *q, int w, int y)
{
    if (b->rows && (q == b->row[b->rows - 1] || !memcmp(q, b->row[b->rows - 1], w))) {
        b->dots[b->rows - 1] |= 1 << y;
    } else {
        b->row[b->rows] = q;
        b->dots[b->rows++] = 1 << y;
    }
}

// w 列の帯を Sixel に。map: 番号の読み替え（なければ NULL）、pos: 列 → 出す点の位置（横に広げるとき。なければ NULL）
static void encode_band(Text *t, const Band *band, int w, const uint8_t *map, Dot *e, const int *pos)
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
    t->len = 0;
    bool first = true;
    for (int c = 0; c < 256; c++) {
        if (head[c] < 0)
            continue;
        char *name = room(t, 16), *q = name;
        if (!first)
            *q++ = '$';
        *q++ = '#';
        t->len += put_number(q, map ? map[c] : c) - name;
        first = false;
        int at = 0;
        for (int i = head[c]; i >= 0;) {
            int j = e[i].next, len = e[i].len;
            for (; j >= 0 && e[j].x == e[i].x + len && e[j].bits == e[i].bits; j = e[j].next)
                len += e[j].len;
            char *o = room(t, 16), *s = o;
            int from = e[i].x, to = from + len;
            if (pos)
                from = pos[from], to = pos[to];
            o = put_run(o, 0, from - at);
            o = put_run(o, e[i].bits, to - from);
            t->len += o - s;
            at = to;
            i = j;
        }
    }
}

// ---- 色の番号の絵（term_show_indexed）。広げず・色に直さず、小さい絵のまま比べて Sixel にする ----

static struct {
    const uint8_t *pix;             // 今出している絵（ふつうの絵のときは NULL）
    const uint32_t *pal;
    int w, h;
    uint8_t *old;                   // 前に出した絵
    uint32_t old_pal[256];
    int *col, *row;                 // もとの列・行の始まる、出す点の位置（w + 1・h + 1 個）
} ix;

// 使う色だけに番号を付ける
static void indexed_colors(Palette *p, uint8_t *map, int c0, int c1, int r0, int r1)
{
    uint8_t used[256] = {0};
    p->n = 0;
    for (int r = r0; r < r1; r++)
        for (int c = c0; c < c1; c++)
            used[ix.pix[r * ix.w + c]] = 1;
    for (int i = 0; i < 256; i++)
        if (used[i]) {
            p->color[p->n] = ix.pal[i] & 0xFFFFFF;
            map[i] = p->n++;
        }
}

static int cut_at(const int *cut, int n, int at)       // cut[i] <= at < cut[i + 1] の i
{
    int lo = 0;
    while (n - lo > 1) {
        int m = (lo + n) / 2;
        if (cut[m] <= at)
            lo = m;
        else
            n = m;
    }
    return lo;
}

static void indexed_bands(Text *bands, Palette *pal, int nb, int x0, int y0, int w, int h)
{
    static int pos[4097];
    uint8_t map[256];
    int c0 = cut_at(ix.col, ix.w, x0), c1 = cut_at(ix.col, ix.w, x0 + w - 1) + 1;
    int r0 = cut_at(ix.row, ix.h, y0), r1 = cut_at(ix.row, ix.h, y0 + h - 1) + 1;
    indexed_colors(pal, map, c0, c1, r0, r1);
    for (int c = c0; c <= c1; c++) {
        int x = ix.col[c] - x0;
        pos[c - c0] = x < 0 ? 0 : x > w ? w : x;
    }
#pragma omp parallel if (w * h > 40000)
    {
        Dot *e = malloc((c1 - c0) * 6 * sizeof(*e));
#pragma omp for schedule(dynamic, 2)
        for (int b = 0; b < nb; b++) {
            Band band = {.rows = 0};
            int r = cut_at(ix.row, ix.h, y0 + b * 6);
            for (int y = b * 6; y < h && y < b * 6 + 6; y++) {
                while (ix.row[r + 1] <= y0 + y)
                    r++;
                band_add(&band, ix.pix + r * ix.w + c0, c1 - c0, y - b * 6);
            }
            encode_band(&bands[b], &band, c1 - c0, map, e, pos);
        }
        free(e);
    }
}

// 変わったますに印を付けて、絵を覚える
static void indexed_update(int tw, int th)
{
    bool all = all_dirty || memcmp(ix.pal, ix.old_pal, sizeof(ix.old_pal)) != 0;
    memset(dirty, all, tw * th);
    for (int r = 0; r < ix.h && !all; r++) {
        const uint8_t *p = ix.pix + r * ix.w, *q = ix.old + r * ix.w;
        if (!memcmp(p, q, ix.w))
            continue;
        int ty0 = ix.row[r] / term.tile_h, ty1 = (ix.row[r + 1] - 1) / term.tile_h;
        for (int c = 0, e; c < ix.w; c = e) {
            e = c + 8 < ix.w ? c + 8 : ix.w;
            if (!memcmp(p + c, q + c, e - c))
                continue;
            for (int ty = ty0; ty <= ty1; ty++)
                for (int tx = ix.col[c] / term.tile_w; tx <= (ix.col[e] - 1) / term.tile_w; tx++)
                    dirty[ty * tw + tx] = true;
        }
    }
    memcpy(ix.old, ix.pix, (size_t)ix.w * ix.h);
    memcpy(ix.old_pal, ix.pal, sizeof(ix.old_pal));
}

static void show_rect(int tx0, int ty0, int tx1, int ty1)      // ますの範囲（両端を含む）を Sixel で
{
    static uint8_t *idx;
    static size_t idx_size;
    static Text *bands;
    static int band_cap;
    static Palette pal;
    int x0 = tx0 * term.tile_w, y0 = ty0 * term.tile_h;
    int w = (tx1 + 1) * term.tile_w, h = (ty1 + 1) * term.tile_h;
    w = (w < term.pic_w ? w : term.pic_w) - x0;
    h = (h < term.pic_h ? h : term.pic_h) - y0;
    if (!ix.pix && idx_size < (size_t)w * h) {
        idx_size = (size_t)w * h;
        free(idx);
        idx = malloc(idx_size);
    }
    int nb = (h + 5) / 6;
    if (nb > band_cap) {
        bands = realloc(bands, nb * sizeof(*bands));
        memset(bands + band_cap, 0, (nb - band_cap) * sizeof(*bands));
        band_cap = nb;
    }
    if (ix.pix) {
        indexed_bands(bands, &pal, nb, x0, y0, w, h);
    } else {
        int part = (nb + PARTS - 1) / PARTS;                // 帯の数
        bool parts = pick_colors(&pal, idx, x0, y0, w, h, part * 6);
#pragma omp parallel if (w * h > 40000)
        {
            Dot *e = malloc(w * 6 * sizeof(*e));
#pragma omp for schedule(dynamic, 2)
            for (int b = 0; b < nb; b++) {
                Band band = {.rows = 0};
                for (int y = b * 6; y < h && y < b * 6 + 6; y++)
                    band_add(&band, idx + (size_t)y * w, w, y - b * 6);
                encode_band(&bands[b], &band, w, parts ? part_map[b / part] : NULL, e, NULL);
            }
            free(e);
        }
    }
    putf("\033[%d;%dH\033P0;1q\"1;1;%d;%d", term.pic_y + ty0 + 1, term.pic_x + tx0 + 1, w, h);
    for (int i = 0; i < pal.n; i++) {
        uint32_t c = pal.color[i];
        putf("#%d;2;%d;%d;%d", i, ((c & 255) * 100 + 127) / 255, ((c >> 8 & 255) * 100 + 127) / 255, ((c >> 16 & 255) * 100 + 127) / 255);
    }
    for (int b = 0; b < nb; b++) {
        memcpy(room(&out, bands[b].len + 1), bands[b].p, bands[b].len);
        out.len += bands[b].len;
        if (b + 1 < nb)
            out.p[out.len++] = '-';
    }
    term_put("\033\\");
}

// 変わったますを四角にまとめて送る（横に続くもの、上の行と同じ幅のもの）。多すぎれば全部を囲む 1 つに
static void show_sixel(int tw, int th)
{
    enum { MAX = 24 };
    struct { int x0, y0, x1, y1; } r[MAX + 1], all = {tw, th, -1, -1};
    int n = 0;
    for (int y = 0; y < th; y++) {
        for (int x = 0; x < tw; x++) {
            if (!dirty[y * tw + x])
                continue;
            int e = x;
            while (e + 1 < tw && dirty[y * tw + e + 1])
                e++;
            all.x0 = x < all.x0 ? x : all.x0;
            all.x1 = e > all.x1 ? e : all.x1;
            all.y0 = y < all.y0 ? y : all.y0;
            all.y1 = y;
            int i = 0;
            while (i < n && !(r[i].y1 == y - 1 && r[i].x0 == x && r[i].x1 == e))
                i++;
            if (i < n) {
                r[i].y1 = y;
            } else if (n <= MAX) {
                r[n].x0 = x, r[n].x1 = e, r[n].y0 = r[n].y1 = y;
                n++;
            }
            x = e;
        }
    }
    if (n > MAX) {
        show_rect(all.x0, all.y0, all.x1, all.y1);
        return;
    }
    for (int i = 0; i < n; i++)
        show_rect(r[i].x0, r[i].y0, r[i].x1, r[i].y1);
}

static void show_blocks(int tw, int th)
{
    uint32_t fg = ~0u, bg = ~0u;
    int at_x = -1, at_y = -1;
    for (int y = 0; y < th; y++) {
        for (int x = 0; x < tw; x++) {
            if (!dirty[y * tw + x])
                continue;
            uint32_t a = shown[(size_t)y * 2 * term.pic_w + x], b = y * 2 + 1 < term.pic_h ? shown[(size_t)(y * 2 + 1) * term.pic_w + x] : 0;
            if (x != at_x || y != at_y)
                putf("\033[%d;%dH", term.pic_y + y + 1, term.pic_x + x + 1);
            if (a != fg)
                putf("\033[38;2;%d;%d;%dm", a & 255, a >> 8 & 255, a >> 16 & 255);
            if (b != bg)
                putf("\033[48;2;%d;%d;%dm", b & 255, b >> 8 & 255, b >> 16 & 255);
            term_put("▀");
            fg = a, bg = b, at_x = x + 1, at_y = y;
        }
    }
    if (at_x >= 0)
        term_put("\033[0m");
}

bool term_ready(void)
{
    if (term.waiting && term_now_ms() - term.asked > 2000)     // 答えない端末
        term.waiting = 0;
    // 答えが遅い（絵が大きい・回線が細い）ときに先へ送ると、その分キーに遅れて動くだけなので、1 枚減らす
    return term.waiting < (term.lag > 100 ? WAITING_MAX - 1 : WAITING_MAX);
}

static void show(const uint32_t *rgba, const uint64_t *rows, int shift)      // rgba が NULL なら ix の絵
{
    int tw = (term.pic_w + term.tile_w - 1) / term.tile_w, th = (term.pic_h + term.tile_h - 1) / term.tile_h;
    term_put("\033[?2026h");                     // 終わるまで画面を変えない印（知らない端末は無視する）
    int start = out.len;
    if (all_dirty)
        term_put("\033[2J");
    if (rgba)
        update(rgba, rows, shift, tw, th);
    else
        indexed_update(tw, th);
    if (mode == SIXEL)
        show_sixel(tw, th);
    else
        show_blocks(tw, th);
    all_dirty = false;
    if (out.len == start) {
        out.len = 0;
        return;
    }
    term_put("\033[?2026l");
    if (term.tty) {
        term_put("\033[5n");
        term.asked = term.sent[term.waiting++] = term_now_ms();
    }
    term_send();
}

void term_show(const uint32_t *rgba, int w, int h, const uint64_t *rows, int shift)
{
    if (!term.is_open || mode == NONE)
        return;
    if (w != term.src_w || h != term.src_h || !shown)
        place(w, h);
    if (shown && dirty)
        show(rgba, rows, shift);
}

static void indexed_place(int w, int h)
{
    free(ix.old);
    free(ix.col);
    free(ix.row);
    ix.w = w, ix.h = h;
    ix.old = malloc((size_t)w * h);
    ix.col = malloc((w + 1) * sizeof(int));
    ix.row = malloc((h + 1) * sizeof(int));
    if (!ix.old || !ix.col || !ix.row)
        abort();
    for (int i = 0; i <= w; i++)            // 出す点 x は、もとの列 x * w / pic_w
        ix.col[i] = ((int64_t)i * term.pic_w + w - 1) / w;
    for (int i = 0; i <= h; i++)
        ix.row[i] = ((int64_t)i * term.pic_h + h - 1) / h;
    all_dirty = true;
}

void term_show_indexed(const uint8_t *pix, int w, int h, const uint32_t pal[256], int out_w, int out_h)
{
    if (!term.is_open || mode == NONE || w < 1 || h < 1 || out_w < w || out_h < h)
        return;
    if (out_w != term.src_w || out_h != term.src_h || !shown) {
        place(out_w, out_h);
        ix.w = 0;
    }
    if (!shown || !dirty)
        return;
    if (mode == SIXEL && term.pic_w == out_w && term.pic_h == out_h) {
        if (w != ix.w || h != ix.h)
            indexed_place(w, h);
        ix.pix = pix, ix.pal = pal;
        show(NULL, NULL, 0);
        ix.pix = NULL;
        return;
    }
    // 端末に入らないので縮める・文字で出す: 広げてから、ふつうの絵として
    uint32_t *big = malloc((size_t)out_w * out_h * sizeof(*big));
    uint64_t *rows = malloc(out_h * sizeof(*rows));
    int shift = 0;
    while (out_w >> shift > 64)
        shift++;
    for (int y = 0; big && rows && y < out_h; y++) {
        const uint8_t *s = pix + (int64_t)y * h / out_h * w;
        uint32_t *d = big + (size_t)(out_h - 1 - y) * out_w;
        rows[y] = ~0ull;
        for (int x = 0; x < out_w; x++)
            d[x] = pal[s[(int64_t)x * w / out_w]];
    }
    if (big && rows)
        term_show(big, out_w, out_h, rows, shift);
    free(big);
    free(rows);
}

// ---- 始めと終わり ----

static void on_signal(int sig)
{
    term_close();
    signal(sig, SIG_DFL);
    raise(sig);
}

bool term_open(void)
{
    const char *e = getenv("RAYLIB_TERMINAL");
    if (term.is_open)
        return true;
    term.tty = isatty(0) && isatty(1) && tcgetattr(0, &saved) == 0;
    if (!term.tty && !e)
        return false;
    mode = !e ? BLOCKS : !strcmp(e, "sixel") ? SIXEL : !strcmp(e, "none") ? NONE : BLOCKS;
    term.cell_w = 10;
    term.cell_h = 20;
    term_read_size();
    term.is_open = true;
    if (!term.tty) {
        term_put("\033[2J");
        return true;
    }
    static bool registered;
    if (!registered) {
        registered = true;
        atexit(term_close);
        signal(SIGTERM, on_signal);
        signal(SIGHUP, on_signal);
        signal(SIGINT, on_signal);
        signal(SIGWINCH, term_on_resize);
    }
    struct termios raw = saved;
    raw.c_lflag &= ~(ICANON | ECHO | ISIG | IEXTEN);
    raw.c_iflag &= ~(IXON | ICRNL);
    raw.c_cc[VMIN] = 1;
    raw.c_cc[VTIME] = 0;
    tcsetattr(0, TCSANOW, &raw);
    // 1 文字の大きさ、マウスの位置を点で送れるか、キーを放したことも送れるか、Sixel を出せるか（端末の種類の答えの 4）を聞く
    term_put("\033[?1049h\033[?25l\033[2J\033[16t\033[?1016$p\033[?9001$p\033[c");
    term_send();
    term.got_da = term.has_sixel = term.pixel_mouse = term.key_up = false;
    for (int64_t end = term_now_ms() + 1500, t; !term.got_da && (t = term_now_ms()) < end;)
        term_wait(end - t);
    if (!e && term.has_sixel)
        mode = SIXEL;
    term_put("\033[?1003h\033[?1006h");
    if (term.pixel_mouse)
        term_put("\033[?1016h");
    if (term.key_up)
        term_put("\033[?9001h");
    term_send();
    return true;
}

void term_close(void)
{
    if (!term.is_open)
        return;
    term.is_open = false;
    if (!term.tty)
        return;
    out.len = 0;
    if (term.pixel_mouse)
        term_put("\033[?1016l");
    if (term.key_up)
        term_put("\033[?9001l\033[c");
    term.got_da = !term.key_up;
    term_put("\033[?1006l\033[?1003l\033[0m\033[?25h\033[?1049l");
    term_send();
    for (int64_t end = term_now_ms() + 300; (term.waiting || !term.got_da) && term_now_ms() < end;)      // 答えと、キーの知らせがシェルに届かないように、受け取っておく
        term_wait(end - term_now_ms());
    term.waiting = 0;
    tcsetattr(0, TCSAFLUSH, &saved);
}
