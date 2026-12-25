// 端末を、絵の出る 1 枚の画面として使う
//
// 出すほう: 絵を端末の 1 文字の大きさのます目に分け、前に出したものと違うますだけを、四角にまとめて送る。
//   Sixel の出る端末には本物の点で、なければ「▀」の文字の前と後ろの色で（1 文字で縦 2 点）。
//   絵を 1 枚送るたびに ESC [ 5 n と聞き、端末が答えるまで次を送らない（先に送り続けると、絵が端末の側にたまって
//   キーに遅れて動く）。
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

static uint32_t *shown, *next;              // 端末に出ている絵と、次に出す絵（0xBBGGRR）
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
    free(next);
    shown = malloc(term.pic_w * term.pic_h * sizeof(*shown));
    next = malloc(term.pic_w * term.pic_h * sizeof(*next));
    free(dirty);
    dirty = malloc(term.cols * term.rows);
    all_dirty = true;
}

void term_size(int *w, int *h)
{
    *w = term.cols * term.cell_w;
    *h = term.rows * term.cell_h - (mode == SIXEL ? 6 : 0);
}

// もとの絵を、出す大きさにして next に（縮めるときは、重なる点の平均）
static void shrink(const uint32_t *p)
{
    if (term.pic_w == term.src_w && term.pic_h == term.src_h) {
#pragma omp parallel for if (term.pic_w * term.pic_h > 40000)
        for (int i = 0; i < term.pic_w * term.pic_h; i++)
            next[i] = p[i] & 0xFFFFFF;
        return;
    }
#pragma omp parallel for
    for (int y = 0; y < term.pic_h; y++) {
        for (int x = 0; x < term.pic_w; x++) {
            uint32_t r = 0, g = 0, b = 0, n = 0;
            for (int j = cut_y[y]; j < cut_y[y + 1]; j++) {
                const uint32_t *q = p + (size_t)j * term.src_w;
                for (int i = cut_x[x]; i < cut_x[x + 1]; i++, n++) {
                    r += q[i] & 255;
                    g += q[i] >> 8 & 255;
                    b += q[i] >> 16 & 255;
                }
            }
            next[y * term.pic_w + x] = r / n | g / n << 8 | b / n << 16;
        }
    }
}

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
static void pick_colors(Palette *p, uint8_t *idx, int x0, int y0, int w, int h)
{
    static const uint8_t bayer[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};
    for (int bits = 8; bits >= 4; bits -= bits == 8 ? 2 : 1) {
        p->n = 0;
        memset(p->key, 0, sizeof(p->key));
        bool ok = true;
        uint32_t last = ~0u;
        int at = 0;
        for (int y = 0; y < h && ok; y++) {
            const uint32_t *q = next + (size_t)(y0 + y) * term.pic_w + x0;
            uint8_t *d = idx + (size_t)y * w;
            for (int x = 0; x < w; x++) {
                if (q[x] != last) {
                    last = q[x];
                    at = find_color(p, bits == 8 ? last : round_color(last, bits));
                    if (at < 0) {
                        ok = false;
                        break;
                    }
                }
                d[x] = at;
            }
        }
        if (ok)
            return;
    }
    p->n = 252;
    for (int i = 0; i < 252; i++)
        p->color[i] = i / 42 * 51 | (i / 6 % 7 * 255 / 6) << 8 | (i % 6 * 51) << 16;
    for (int y = 0; y < h; y++) {
        const uint32_t *q = next + (size_t)(y0 + y) * term.pic_w + x0;
        for (int x = 0; x < w; x++) {
            int t = bayer[(y0 + y) & 3][(x0 + x) & 3] * 16 + 8;
            int r = ((q[x] & 255) * 5 + t) >> 8, g = ((q[x] >> 8 & 255) * 6 + t) >> 8, b = ((q[x] >> 16 & 255) * 5 + t) >> 8;
            idx[(size_t)y * w + x] = r * 42 + g * 6 + b;
        }
    }
}

// ---- Sixel ----
//
// 縦 6 点の帯ごとに、使う色の数だけ「どの点に打つか」の列を並べる。1 文字が縦 6 点（? に 6 ビットを足した文字）で、
// !n は次の文字の n 回の繰り返し、$ は帯の頭へ戻る、- は次の帯へ

static char *put_run(char *o, int bits, int n)
{
    if (n > 3) {
        char d[8];
        int k = 0;
        for (; n; n /= 10)
            d[k++] = '0' + n % 10;
        *o++ = '!';
        while (k)
            *o++ = d[--k];
        n = 1;
    }
    while (n-- > 0)
        *o++ = '?' + bits;
    return o;
}

typedef struct { int16_t x, bits; int next; } Dot;     // 色ごとに、x の順のつながり

static void encode_band(Text *t, const uint8_t *p, int w, int h, Dot *e)
{
    int head[256], tail[256], n = 0;
    memset(head, -1, sizeof(head));
    for (int x = 0; x < w; x++) {
        int start = n;
        for (int y = 0; y < h; y++) {
            int c = p[y * w + x];
            if (head[c] >= 0 && tail[c] >= start) {
                e[tail[c]].bits |= 1 << y;
                continue;
            }
            e[n] = (Dot){.x = x, .bits = 1 << y, .next = -1};
            if (head[c] < 0)
                head[c] = n;
            else
                e[tail[c]].next = n;
            tail[c] = n++;
        }
    }
    t->len = 0;
    bool first = true;
    for (int c = 0; c < 256; c++) {
        if (head[c] < 0)
            continue;
        t->len += sprintf(room(t, 16), first ? "#%d" : "$#%d", c);
        first = false;
        int at = 0;
        for (int i = head[c]; i >= 0;) {
            int j = e[i].next, len = 1;
            for (; j >= 0 && e[j].x == e[i].x + len && e[j].bits == e[i].bits; j = e[j].next)
                len++;
            char *o = room(t, 16), *s = o;
            o = put_run(o, 0, e[i].x - at);
            o = put_run(o, e[i].bits, len);
            t->len += o - s;
            at = e[i].x + len;
            i = j;
        }
    }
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
    pick_colors(&pal, idx, x0, y0, w, h);
#pragma omp parallel if (w * h > 40000)
    {
        Dot *e = malloc(w * 6 * sizeof(*e));
#pragma omp for schedule(dynamic, 2)
        for (int b = 0; b < nb; b++)
            encode_band(&bands[b], idx + (size_t)b * 6 * w, w, h - b * 6 < 6 ? h - b * 6 : 6, e);
        free(e);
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

// ---- 変わった所 ----

static void find_dirty(int tw, int th)
{
    memset(dirty, all_dirty, tw * th);
    if (all_dirty)
        return;
#pragma omp parallel for if (term.pic_w * term.pic_h > 40000)
    for (int ty = 0; ty < th; ty++) {
        bool *d = dirty + ty * tw;
        for (int y = ty * term.tile_h; y < (ty + 1) * term.tile_h && y < term.pic_h; y++) {
            const uint32_t *a = next + (size_t)y * term.pic_w, *b = shown + (size_t)y * term.pic_w;
            if (!memcmp(a, b, term.pic_w * sizeof(*a)))          // ほとんどの行は変わらない
                continue;
            for (int tx = 0; tx < tw; tx++) {
                int x = tx * term.tile_w, w = term.pic_w - x < term.tile_w ? term.pic_w - x : term.tile_w;
                d[tx] = d[tx] || memcmp(a + x, b + x, w * sizeof(*a));
            }
        }
    }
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
            uint32_t a = next[(size_t)y * 2 * term.pic_w + x], b = y * 2 + 1 < term.pic_h ? next[(size_t)(y * 2 + 1) * term.pic_w + x] : 0;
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

#define WAITING_MAX 2                       // 1 枚だけだと、ssh の往復の間、次を送れない

bool term_ready(void)
{
    if (term.waiting && term_now_ms() - term.asked > 2000)     // 答えない端末
        term.waiting = 0;
    return term.waiting < WAITING_MAX;
}

void term_show(const uint32_t *rgba, int w, int h)
{
    if (!term.is_open || mode == NONE)
        return;
    if (w != term.src_w || h != term.src_h || !shown)
        place(w, h);
    if (!shown || !next || !dirty)
        return;
    shrink(rgba);
    int tw = (term.pic_w + term.tile_w - 1) / term.tile_w, th = (term.pic_h + term.tile_h - 1) / term.tile_h;
    term_put("\033[?2026h");                     // 終わるまで画面を変えない印（知らない端末は無視する）
    int start = out.len;
    if (all_dirty)
        term_put("\033[2J");
    find_dirty(tw, th);
    if (mode == SIXEL)
        show_sixel(tw, th);
    else
        show_blocks(tw, th);
    all_dirty = false;
    uint32_t *t = shown;
    shown = next;
    next = t;
    if (out.len == start) {
        out.len = 0;
        return;
    }
    term_put("\033[?2026l");
    if (term.tty) {
        term_put("\033[5n");
        term.waiting++;
        term.asked = term_now_ms();
    }
    term_send();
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
    // 1 文字の大きさ、マウスの位置を点で送れるか、Sixel を出せるか（端末の種類の答えの 4）を聞く
    term_put("\033[?1049h\033[?25l\033[2J\033[16t\033[?1016$p\033[c");
    term_send();
    term.got_da = term.has_sixel = term.pixel_mouse = false;
    for (int64_t end = term_now_ms() + 1500, t; !term.got_da && (t = term_now_ms()) < end;)
        term_wait(end - t);
    if (!e && term.has_sixel)
        mode = SIXEL;
    term_put("\033[?1003h\033[?1006h");
    if (term.pixel_mouse)
        term_put("\033[?1016h");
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
    term_put("\033[?1006l\033[?1003l\033[0m\033[?25h\033[?1049l");
    term_send();
    for (int64_t end = term_now_ms() + 300; term.waiting && term_now_ms() < end;)      // 答えがシェルに届かないように、受け取っておく
        term_wait(end - term_now_ms());
    term.waiting = 0;
    tcsetattr(0, TCSAFLUSH, &saved);
}
