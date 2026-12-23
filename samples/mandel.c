// マンデルブロ集合をターミナルの中で見て回る（run -fopenmp /usr/share/samples/mandel.c）。
//   矢印: 動かす  + -: 拡大・縮小  1〜5: 見どころへ  c: 色を変える  r: 初めに戻る  q: 終わり
//
// 計算は OpenMP の target（Monocs では GPU。ほかでは CPU）、絵は Sixel（端末に本物の点を出す、文字の並び）で送る。
// Sixel の出る端末が要る（Windows Terminal 1.22 以降など）。Linux でも gcc -fopenmp -O2 mandel.c -lm で動く。
#define _DEFAULT_SOURCE
#include <math.h>
#include <omp.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>

#define COLORS 64               // 0 は集合の中（黒）、ほかは回数で巡る
#define MAX_W 1280
#define MAX_H 960

static int count[MAX_W * MAX_H];            // 点ごとの繰り返しの回数
static uint8_t pixel[MAX_W * MAX_H];        // 色の番号

// ---- 計算 ----

static void mandel_float(int *out, int w, int h, int limit, float x0, float y0, float step)
{
#pragma omp target teams distribute parallel for collapse(2) map(from : out[0 : w * h])
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            float cx = x0 + (float)x * step, cy = y0 + (float)y * step;
            float zx = 0.0f, zy = 0.0f;
            int n = 0;
            while (n < limit && zx * zx + zy * zy < 4.0f) {
                float t = zx * zx - zy * zy + cx;
                zy = 2.0f * zx * zy + cy;
                zx = t;
                n++;
            }
            out[y * w + x] = n;
        }
}

// 深く拡大すると float の桁が足りなくなるので、CPU の double で
static void mandel_double(int *out, int w, int h, int limit, double x0, double y0, double step)
{
#pragma omp parallel for schedule(dynamic, 4)
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            double cx = x0 + x * step, cy = y0 + y * step, zx = 0, zy = 0;
            int n = 0;
            while (n < limit && zx * zx + zy * zy < 4) {
                double t = zx * zx - zy * zy + cx;
                zy = 2 * zx * zy + cy;
                zx = t;
                n++;
            }
            out[y * w + x] = n;
        }
}

// ---- Sixel ----
//
// 縦 6 点の帯ごとに、使う色の数だけ「どの点に打つか」の列を並べる。1 文字が縦 6 点（? に 6 ビットを足した文字）で、
// !n は次の文字の n 回の繰り返し、$ は帯の頭へ戻る、- は次の帯へ。

static char *run(char *o, int bits, int n)
{
    if (n > 3) {
        o += sprintf(o, "!%d", n);
        n = 1;
    }
    while (n-- > 0)
        *o++ = '?' + bits;
    return o;
}

static int encode_band(char *out, const uint8_t *p, int w, int rows)
{
    struct { int16_t x, next; uint8_t bits; } e[MAX_W * 6];     // 色ごとに、x の順のつながり
    int head[COLORS], tail[COLORS], n = 0;
    memset(head, -1, sizeof(head));
    for (int x = 0; x < w; x++) {
        int start = n;
        for (int r = 0; r < rows; r++) {
            int c = p[r * w + x];
            if (head[c] >= 0 && tail[c] >= start) {
                e[tail[c]].bits |= 1 << r;
                continue;
            }
            e[n].x = x;
            e[n].next = -1;
            e[n].bits = 1 << r;
            if (head[c] < 0)
                head[c] = n;
            else
                e[tail[c]].next = n;
            tail[c] = n++;
        }
    }
    char *o = out;
    for (int c = 0; c < COLORS; c++) {
        if (head[c] < 0)
            continue;
        o += sprintf(o, "#%d", c);
        int at = 0;
        for (int i = head[c]; i >= 0;) {
            o = run(o, 0, e[i].x - at);
            int j = e[i].next, len = 1;
            for (; j >= 0 && e[j].x == e[i].x + len && e[j].bits == e[i].bits; j = e[j].next)
                len++;
            o = run(o, e[i].bits, len);
            at = e[i].x + len;
            i = j;
        }
        *o++ = '$';
    }
    *o++ = '-';
    return o - out;
}

// 絵を画面の左上に出す。送った量を返す
static size_t show(int w, int h, int shift)
{
    int bands = (h + 5) / 6;
    size_t room = w * 6 * 8 + COLORS * 8;
    static char *buf;
    static size_t size;
    if (size < room * bands) {
        size = room * bands;
        buf = realloc(buf, size);
    }
    static int len[MAX_H / 6 + 1];
#pragma omp parallel for schedule(dynamic, 2)
    for (int b = 0; b < bands; b++)
        len[b] = encode_band(buf + room * b, pixel + b * 6 * w, w, h - b * 6 < 6 ? h - b * 6 : 6);
    size_t total = printf("\033[H\033P0;1q\"1;1;%d;%d", w, h);
    for (int c = 0; c < COLORS; c++) {
        double a = 2 * M_PI * (c + shift) / (COLORS - 1);
        int r = c ? 50 - 50 * cos(a) : 0, g = c ? 45 - 45 * cos(a + 0.7) : 0, b = c ? 60 - 40 * cos(a + 1.8) : 0;
        total += printf("#%d;2;%d;%d;%d", c, r, g, b);
    }
    for (int b = 0; b < bands; b++)
        total += fwrite(buf + room * b, 1, len[b], stdout);
    return total + printf("\033\\");
}

// ---- 端末 ----

static struct termios saved;

static void restore(void)
{
    printf("\033[?25h\033[?1049l");
    fflush(stdout);
    tcsetattr(0, TCSANOW, &saved);
}

static int key(int ms)          // 1 バイト。来なければ -1
{
    unsigned char c;
    fflush(stdout);
    return poll(&(struct pollfd){.fd = 0, .events = POLLIN}, 1, ms) > 0 && read(0, &c, 1) == 1 ? c : -1;
}

static int pending;             // 端末の答えを待つ間に押されたキー

// キーを 1 つ。矢印は 'U' 'D' 'L' 'R'、端末の答え（ESC [ … 文字）は、その文字に 0x100 を足して、間の数字を a に
static int read_key(int ms, int a[4])
{
    int c = key(ms);
    if (c != 0x1B)
        return c;
    if ((c = key(50)) != '[' && c != 'O')
        return 0x1B;
    memset(a, 0, 4 * sizeof(int));
    for (int n = 0; (c = key(50)) >= 0 && (c < 0x40 || c > 0x7E);)
        if (c == ';')
            n++;
        else if (c >= '0' && c <= '9' && n < 4)
            a[n] = a[n] * 10 + c - '0';
        else if (c == '?' && n < 4)
            a[n] = 0;
    return c >= 'A' && c <= 'D' ? "UDRL"[c - 'A'] : c < 0 ? 0x1B : 0x100 + c;
}

// 端末が今までの分を描き終えるまで待つ（ESC [ 5 n には、そこまで読んでから答える）。先に送り続けると、
// 端末の側に絵がたまって、キーに遅れて動く
static void wait_terminal(void)
{
    int a[4], c;
    printf("\033[5n");
    while ((c = read_key(3000, a)) >= 0 && c != 0x100 + 'n')
        if (c < 0x100)
            pending = c;
}

static int has_sixel(void)      // 端末の種類（DA1）の答えに 4 があるか
{
    int c, found = 0, v = 0;
    printf("\033[c");
    while ((c = key(1000)) >= 0 && c != 'c') {
        if (c >= '0' && c <= '9') {
            v = v * 10 + c - '0';
        } else {
            found |= v == 4;
            v = 0;
        }
    }
    return found || v == 4;
}

// 見どころ（1〜5 のキー）: 真ん中と、絵の幅
static const struct { double x, y, width; } places[] = {
    {-0.7453, 0.1127, 0.0065},                      // 渦の並ぶ谷
    {0.2925, 0.0149, 0.012},                        // 右の切れ込みの渦
    {-1.7575, 0, 0.07},                             // 左の線の上の小さな集合
    {-0.16070135, 1.0375665, 0.00001},              // 上の枝の先
    {-0.743643887037151, 0.13182590420533, 1e-8},   // 1 の渦の奥（double で計算する深さ）
};

int main(void)
{
    if (!isatty(0) || !isatty(1) || tcgetattr(0, &saved) < 0) {
        fprintf(stderr, "mandel: run this in a terminal\n");
        return 1;
    }
    struct termios raw = saved;
    raw.c_lflag &= ~(ICANON | ECHO | ISIG);
    raw.c_cc[VMIN] = 1;
    raw.c_cc[VTIME] = 0;
    tcsetattr(0, TCSANOW, &raw);
    if (!has_sixel()) {
        tcsetattr(0, TCSANOW, &saved);
        fprintf(stderr, "mandel: this terminal cannot show Sixel pictures\n");
        return 1;
    }
    atexit(restore);
    printf("\033[?1049h\033[?25l\033[2J");

    double cx = -0.65, cy = 0, width = 3.4;
    int shift = 0, w = 0, h = 0, a[4];
    for (;;) {
        // 絵は窓に合わせる（下の 1 行は説明）。1 文字の大きさは端末に聞く
        struct winsize ws = {.ws_row = 24, .ws_col = 80};
        ioctl(1, TIOCGWINSZ, &ws);
        int cell_w = 10, cell_h = 20, c;
        printf("\033[16t\033[5n");
        while ((c = read_key(1000, a)) >= 0 && c != 0x100 + 'n')
            if (c == 0x100 + 't' && a[1] > 0 && a[2] > 0)
                cell_h = a[1], cell_w = a[2];
            else if (c < 0x100)
                pending = c;
        int nw = ws.ws_col * cell_w, nh = (ws.ws_row - 1) * cell_h;
        nw = (nw < MAX_W ? nw : MAX_W) / 32 * 32;
        nh = (nh < MAX_H ? nh : MAX_H) / 12 * 12;
        if (nw != w || nh != h)
            printf("\033[2J");
        w = nw;
        h = nh;

        // 粗い絵（縦横半分）をすぐ出し、キーが来なければ細かい絵にする
        for (int half = 1; half >= 0 && !pending; half--) {
            int vw = w >> half, vh = h >> half;
            double step = width / vw, x0 = cx - width / 2, y0 = cy - step * vh / 2;
            int limit = 200 + (width < 3.4 ? (int)(50 * log2(3.4 / width)) : 0), deep = step < 1e-6;
            double t0 = omp_get_wtime();
            if (deep)
                mandel_double(count, vw, vh, limit, x0, y0, step);
            else
                mandel_float(count, vw, vh, limit, x0, y0, step);
            double t1 = omp_get_wtime();
#pragma omp parallel for
            for (int y = 0; y < h; y++)
                for (int x = 0; x < w; x++) {
                    int n = count[(y >> half) * vw + (x >> half)];
                    pixel[y * w + x] = n >= limit ? 0 : 1 + n % (COLORS - 1);
                }
            size_t sent = show(w, h, shift);
            double t2 = omp_get_wtime();
            char line[200];         // 窓の幅より長いと画面が送られるので、切る
            snprintf(line, sizeof(line), "arrows + - 1-5 c r q   zoom %.3g   %dx%d, %d loops%s: compute %.0f ms, "
                     "picture %.0f ms, %zu KB", 3.4 / width, vw, vh, limit, deep ? " (double)" : "",
                     (t1 - t0) * 1e3, (t2 - t1) * 1e3, sent / 1024);
            printf("\033[%d;1H\033[K%.*s", ws.ws_row, ws.ws_col - 1, line);
            wait_terminal();
            if (!pending && (c = read_key(half ? 0 : -1, a)) >= 0)
                pending = c;
        }
        // 押されたキーをまとめて効かせる
        for (c = pending; c >= 0; c = read_key(0, a)) {
            double move = width / 10;
            switch (c) {
            case 'q': case 3: return 0;
            case 'L': cx -= move; break;
            case 'R': cx += move; break;
            case 'U': cy -= move; break;
            case 'D': cy += move; break;
            case '+': case '=': case ';': width = width > 1e-12 ? width / 1.5 : width; break;
            case '-': width = width < 8 ? width * 1.5 : width; break;
            case 'c': shift = (shift + 8) % (COLORS - 1); break;
            case '1': case '2': case '3': case '4': case '5':
                cx = places[c - '1'].x, cy = places[c - '1'].y, width = places[c - '1'].width;
                break;
            case 'r': cx = -0.65, cy = 0, width = 3.4; break;
            }
        }
        pending = 0;
    }
}
