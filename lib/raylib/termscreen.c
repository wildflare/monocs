// 端末を、絵の出る 1 枚の画面として使う
//
// 出すほう: 絵を端末の 1 文字の大きさのます目に分け、前に出したものと違うますだけを、四角にまとめて送る。
//   Sixel の出る端末には本物の点で、なければ「▀」の文字の前と後ろの色で（1 文字で縦 2 点）。
//   絵を 1 枚送るたびに ESC [ 5 n と聞き、答えの来ていない絵が 3 枚（WAITING_MAX）になったら、次を送らずに待つ
//   （先に送り続けると、絵が端末の側にたまってキーに遅れて動く）。
//   絵を Sixel の文字の列に直すのは termsixel.c。受けるほう（キー・マウス）は termkeys.c。
// 環境変数 RAYLIB_TERMINAL（sixel・blocks・none）で出し方を決められる（端末でない所へも出す。試験用）
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "termscreen_int.h"
#include <errno.h>
#include <poll.h>
#include <pthread.h>
#include <semaphore.h>
#include <signal.h>
#include <stdatomic.h>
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

// ---- 1 枚ごとの時刻（環境変数 TERM_TRACE=ファイル を付けたときだけ。端末やつなぎ方を比べる用）----
// 終わるときに「印 マイクロ秒 値」の行で書く: S 絵を送り始めた（待っている絵の数）、A 答えが来た（送ってからのミリ秒）、I キー・マウスが届いた（バイト数）

static struct { int64_t us; int v; char kind; } *trace;
static int trace_n;
enum { TRACE_MAX = 200000 };

void term_trace(char kind, int v)
{
    if (!trace || trace_n >= TRACE_MAX)
        return;
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    trace[trace_n].us = t.tv_sec * 1000000LL + t.tv_nsec / 1000;
    trace[trace_n].v = v;
    trace[trace_n++].kind = kind;
}

static void trace_open(void)
{
    if (getenv("TERM_TRACE") && !trace)
        trace = malloc(TRACE_MAX * sizeof *trace);
}

static void trace_close(void)
{
    FILE *f = trace ? fopen(getenv("TERM_TRACE"), "w") : NULL;
    for (int i = 0; f && i < trace_n; i++)
        fprintf(f, "%c %lld %d\n", trace[i].kind, (long long)(trace[i].us - trace[0].us), trace[i].v);
    if (f)
        fclose(f);
    free(trace);
    trace = NULL;
    trace_n = 0;
}

// ---- 送るもの ----

static Text out;

#define SLOTS 1024

typedef struct {
    uint32_t color[256];                    // 0xBBGGRR
    int n;
    uint32_t key[SLOTS];                    // 色 + 1（0 は空き）
    uint8_t index[SLOTS];
} Palette;

// 絵を Sixel に直して送る仕事は、2 つのスレッドに任せて先に戻り、呼んだ側（ゲームの次のコマの計算）と並べて進める。
// 次の絵を出すときにまだ終わっていなければ、呼んだ側も手伝ってから待つ。仕事の間、絵は写し（ix.old）から読む
typedef struct {
    int x0, y0, w, h;               // 出す点の範囲
    int tall;                       // 縦の引き伸ばしを端末に任せる倍率（1 なら任せない）。帯は、もとの絵の 6 行になる
    int nb, first;                  // 帯の数と、通しの番号の始まり
    int c0, c1, *pos;               // もとの列の範囲と、その出す位置
} Rect;

enum { RECTS = 25, WORKERS = 2 };
static struct {
    Rect rect[RECTS];
    int n, bands;                   // 四角と帯の数
    Text *band;
    int band_cap;
    int *pos;
    atomic_uint_fast64_t used[4];   // 帯で使った色（1 色 1 ビット）
    atomic_int next, left;          // 次に取る帯、まだ終わっていない帯の数
    bool busy;                      // 任せた仕事を、まだ確かめていない（呼ぶ側だけが使う）
    int workers;                    // 動いているスレッドの数（始めていなければ 0、作れなければ -1）
    sem_t work, finished;
} job;

char *room(Text *t, int n)
{
    if (t->len + n > t->cap) {
        t->cap = (t->len + n) * 2;
        t->p = realloc(t->p, t->cap);
        if (!t->p)
            abort();
    }
    return t->p + t->len;
}

static void put_text(const char *s)
{
    int n = strlen(s);
    memcpy(room(&out, n), s, n);
    out.len += n;
}

#define putf(...) (room(&out, 80), out.len += snprintf(out.p + out.len, 80, __VA_ARGS__))

static void send_out(void)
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

void term_put(const char *s)        // ほかから送るものは、任せた絵を送り終えてから
{
    term_flush();
    put_text(s);
}

void term_send(void)
{
    term_flush();
    send_out();
}

void term_put_soon(const char *s)
{
    static Text later;
    if (s) {
        int n = strlen(s);
        memcpy(room(&later, n), s, n);
        later.len += n;
    }
    if (job.busy && sem_trywait(&job.finished) == 0)
        job.busy = false;
    if (job.busy || !later.len)
        return;
    memcpy(room(&out, later.len), later.p, later.len);
    out.len += later.len;
    later.len = 0;
    send_out();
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


// ---- 色を 256 色までに ----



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

// ---- 色の番号の絵（term_show_indexed）。広げず・色に直さず、小さい絵のまま比べて Sixel にする ----

static struct {
    const uint8_t *pix;             // 今出している絵（ふつうの絵のときは NULL）
    const uint32_t *pal;
    int w, h;
    uint8_t *old;                   // 前に出した絵
    uint32_t old_pal[256];
    int screen_h;                   // 置いたときの、画面の縦の点の数
    int *col, *row;                 // もとの列・行の始まる、出す点の位置（w + 1・h + 1 個）
} ix;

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

static void encode_one(int at, uint8_t *plane)
{
    const Rect *r = job.rect;
    while (at >= r->first + r->nb)
        r++;
    int b = at - r->first, line = cut_at(ix.row, ix.h, r->y0 + b * 6 * r->tall);
    uint64_t used[4] = {0};
    Band band = {.rows = 0};
    for (int y = b * 6; y * r->tall < r->h && y < b * 6 + 6; y++) {
        while (ix.row[line + 1] <= r->y0 + y * r->tall)
            line++;
        band_add(&band, ix.old + line * ix.w + r->c0, r->c1 - r->c0, y - b * 6);
    }
    encode_band(&job.band[at], &band, r->c1 - r->c0, NULL, plane, r->pos, used);
    for (int i = 0; i < 4; i++)
        atomic_fetch_or(&job.used[i], used[i]);
}

static void put_rect(int x0, int y0, int w, int h, int tall, const uint32_t *color, int n, const uint64_t *used, const Text *bands, int nb)
{
    putf("\033[%d;%dH\033P0;1q\"%d;1;%d;%d", term.pic_y + y0 / term.tile_h + 1, term.pic_x + x0 / term.tile_w + 1, tall, w, h);
    for (int i = 0; i < n; i++) {
        if (used && !(used[i / 64] >> i % 64 & 1))
            continue;
        uint32_t c = color[i];
        putf("#%d;2;%d;%d;%d", i, ((c & 255) * 100 + 127) / 255, ((c >> 8 & 255) * 100 + 127) / 255, ((c >> 16 & 255) * 100 + 127) / 255);
    }
    for (int b = 0; b < nb; b++) {
        memcpy(room(&out, bands[b].len + 1), bands[b].p, bands[b].len);
        out.len += bands[b].len;
        if (b + 1 < nb)
            out.p[out.len++] = '-';
    }
    put_text("\033\\");
}

static void end_picture(void)
{
    put_text("\033[?2026l");
    if (term.tty)
        put_text("\033[5n");
    send_out();
}

typedef struct { uint8_t *plane; size_t size; } Bench;          // スレッドごとの作業場所（使い回す）

static void work(Bench *own)        // 残っている帯を片付ける。最後の帯を終えたものが、まとめて送る
{
    for (int at; (at = atomic_fetch_add(&job.next, 1)) < job.bands;) {
        if (own->size < PLANES(ix.w)) {
            free(own->plane);
            own->plane = calloc(own->size = PLANES(ix.w), 1);
        }
        encode_one(at, own->plane);
        if (atomic_fetch_sub(&job.left, 1) == 1) {
            uint64_t used[4];
            for (int i = 0; i < 4; i++)
                used[i] = atomic_load(&job.used[i]);
            for (int i = 0; i < job.n; i++) {
                const Rect *r = &job.rect[i];
                put_rect(r->x0, r->y0, r->w, r->h, r->tall, ix.old_pal, 256, used, job.band + r->first, r->nb);
            }
            end_picture();
            sem_post(&job.finished);
        }
    }
}

static void *worker(void *arg)
{
    Bench own = {0};
    for (;;)
        if (sem_wait(&job.work) == 0)
            work(&own);
    return arg;
}

void term_flush(void)
{
    if (!job.busy)
        return;
    static Bench own;
    work(&own);
    while (sem_wait(&job.finished) != 0) {}         // シグナルで戻ることがある
    job.busy = false;
}

static void start_job(void)         // job.rect の n 個の四角を出す
{
    int bands = 0;
    if (!job.workers) {
        sem_init(&job.work, 0, 0);
        sem_init(&job.finished, 0, 0);
        sigset_t all, old;          // シグナルは、呼んだ側のスレッドで受ける
        sigfillset(&all);
        pthread_sigmask(SIG_BLOCK, &all, &old);
        for (pthread_t t; job.workers < WORKERS && pthread_create(&t, NULL, worker, NULL) == 0; job.workers++)
            pthread_detach(t);
        pthread_sigmask(SIG_SETMASK, &old, NULL);
        job.workers = job.workers ? job.workers : -1;
    }
    job.pos = realloc(job.pos, RECTS * (ix.w + 1) * sizeof(int));
    for (int i = 0; i < job.n; i++) {
        Rect *r = &job.rect[i];
        r->tall = term.tall && term.pic_h % ix.h == 0 ? term.pic_h / ix.h : 1;
        if (r->tall > 1) {                          // 行の途中からは始められない。下の端の行は、最後まで
            int tall = r->tall;
            while (r->y0 % tall)
                r->y0 -= term.tile_h, r->h += term.tile_h;
            r->h = (r->h + tall - 1) / tall * tall;
            int bottom = term.pic_y * term.tile_h + r->y0 + (r->h + 6 * tall - 1) / (6 * tall) * 6 * tall;
            if (bottom > ix.screen_h)               // 終わりの帯が画面をはみ出すと、画面が送られる
                r->tall = 1;
        }
        r->nb = (r->h + 6 * r->tall - 1) / (6 * r->tall);
        r->first = bands;
        bands += r->nb;
        r->c0 = cut_at(ix.col, ix.w, r->x0), r->c1 = cut_at(ix.col, ix.w, r->x0 + r->w - 1) + 1;
        r->pos = job.pos + i * (ix.w + 1);
        for (int c = r->c0; c <= r->c1; c++) {
            int x = ix.col[c] - r->x0;
            r->pos[c - r->c0] = x < 0 ? 0 : x > r->w ? r->w : x;
        }
    }
    if (bands > job.band_cap) {
        job.band = realloc(job.band, bands * sizeof(*job.band));
        memset(job.band + job.band_cap, 0, (bands - job.band_cap) * sizeof(*job.band));
        job.band_cap = bands;
    }
    for (int i = 0; i < 4; i++)
        atomic_store(&job.used[i], 0);
    job.bands = bands;
    job.busy = true;
    atomic_store(&job.left, bands);
    atomic_store(&job.next, 0);
    for (int i = 0; i < job.workers; i++)
        sem_post(&job.work);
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
    if (idx_size < (size_t)w * h) {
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
    int part = (nb + PARTS - 1) / PARTS;                    // 帯の数
    bool parts = pick_colors(&pal, idx, x0, y0, w, h, part * 6);
#pragma omp parallel if (w * h > 40000)
    {
        uint8_t *plane = calloc(PLANES(w), 1);
#pragma omp for schedule(dynamic, 2)
        for (int b = 0; b < nb; b++) {
            Band band = {.rows = 0};
            for (int y = b * 6; y < h && y < b * 6 + 6; y++)
                band_add(&band, idx + (size_t)y * w, w, y - b * 6);
            encode_band(&bands[b], &band, w, parts ? part_map[b / part] : NULL, plane, NULL, (uint64_t[4]){0});
        }
        free(plane);
    }
    put_rect(x0, y0, w, h, 1, pal.color, pal.n, NULL, bands, nb);
}

// 変わったますを四角にまとめて送る（横に続くもの、上の行と同じ幅のもの）。多すぎれば全部を囲む 1 つに
static void show_sixel(int tw, int th)
{
    enum { MAX = RECTS - 1 };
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
    if (n > MAX)
        r[0].x0 = all.x0, r[0].y0 = all.y0, r[0].x1 = all.x1, r[0].y1 = all.y1, n = 1;
    if (ix.pix) {
        for (int i = 0; i < n; i++) {
            Rect *q = &job.rect[i];
            int w = (r[i].x1 + 1) * term.tile_w, h = (r[i].y1 + 1) * term.tile_h;
            q->x0 = r[i].x0 * term.tile_w, q->y0 = r[i].y0 * term.tile_h;
            q->w = (w < term.pic_w ? w : term.pic_w) - q->x0;
            q->h = (h < term.pic_h ? h : term.pic_h) - q->y0;
        }
        job.n = n;
        return;                             // 続きは start_job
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
            put_text("▀");
            fg = a, bg = b, at_x = x + 1, at_y = y;
        }
    }
    if (at_x >= 0)
        put_text("\033[0m");
}

bool term_ready(void)
{
    if (term.waiting && term_now_ms() - term.asked > 2000)     // 答えない端末
        term.waiting = 0;
    // 答えが遅い（絵が大きい・回線が細い）ときに先へ送ると、その分キーに遅れて動くだけなので、1 枚減らす
    return term.waiting < (term.lag > 100 ? WAITING_MAX - 1 : WAITING_MAX);
}

// 空きができるたびに送ると、回線の揺れがそのまま絵の間隔になり、枚数は多くてもガタついて見える（ブラウザの端末で、間隔の
// ばらつきが ssh の 2 倍）。1 枚にかかる時間に合わせて間をあける。1 枚だけ待っていれば少し早め、2 枚なら遅めにして、
// たまる絵をほぼ 1 枚に保つ（操作への遅れも減る）。答えが遅くても絵がたまっていなければ、往復が長いだけなので、つめて送る
// （そうしないと、自分があけた間を「かかる時間」と見て、遅くなったまま戻らない）。環境変数 TERM_PACE=0 で止める（比べる用）
bool term_even(void)
{
    static int off = -1;
    if (off < 0)
        off = getenv("TERM_PACE") && !atoi(getenv("TERM_PACE"));
    if (off || !term.waiting)
        return true;
    double since = term_now_ms() - term.sent[term.waiting - 1];
    double gap = term.each * (term.waiting == 1 ? 0.85 : 1.25) * (term.queued > term.each * 0.25 + 2 ? 1 : 0.3);
    return since >= gap - 3;      // ゲームのコマは約 14 ミリ秒ごとなので、少し早くてもよい
}

static void show(const uint32_t *rgba, const uint64_t *rows, int shift)      // rgba が NULL なら ix の絵
{
    int tw = (term.pic_w + term.tile_w - 1) / term.tile_w, th = (term.pic_h + term.tile_h - 1) / term.tile_h;
    put_text("\033[?2026h");                     // 終わるまで画面を変えない印（知らない端末は無視する）
    int start = out.len;
    if (all_dirty)
        put_text("\033[2J");
    if (rgba)
        update(rgba, rows, shift, tw, th);
    else
        indexed_update(tw, th);
    job.n = 0;
    if (mode == SIXEL)
        show_sixel(tw, th);
    else
        show_blocks(tw, th);
    all_dirty = false;
    if (out.len == start && !job.n) {
        out.len = 0;
        return;
    }
    term_trace('S', term.waiting);
    if (term.tty)
        term.asked = term.sent[term.waiting++] = term_now_ms();
    if (job.n)
        start_job();
    else
        end_picture();
}

void term_show(const uint32_t *rgba, int w, int h, const uint64_t *rows, int shift)
{
    if (!term.is_open || mode == NONE)
        return;
    term_flush();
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
    ix.screen_h = term.rows * term.cell_h;
    all_dirty = true;
}

void term_show_indexed(const uint8_t *pix, int w, int h, const uint32_t pal[256], int out_w, int out_h)
{
    if (!term.is_open || mode == NONE || w < 1 || h < 1 || out_w < w || out_h < h)
        return;
    term_flush();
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
    // Sixel の 1 点を縦に引き伸ばせるか（Windows Terminal はできる。無視する端末もある）: 4 倍で 10 帯送り、どこまで下がったかを聞く
    if (mode == SIXEL && term.rows * term.cell_h > 300) {
        term.row_is = -1;
        term_put("\033[H\033P0;1q\"4;1;1;1----------\033\\\033[6n\033[2J");
        term_send();
        for (int64_t end = term_now_ms() + 500, t; term.row_is < 0 && (t = term_now_ms()) < end;)
            term_wait(end - t);
        term.row_is = term.row_is < 0 ? 0 : term.row_is;
        term.tall = (term.row_is - 1) * term.cell_h > 150;      // 引き伸ばせば 240 点、無視すれば 60 点
    }
    trace_open();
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
    term_flush();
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
    trace_close();
}
