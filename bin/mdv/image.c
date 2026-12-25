// 画像: 読んで、画面に収まる大きさに縮め、256 色までに減らして出す。
// 開いたときは大きさだけを調べ、中身は初めて画面に出るときに読む（画像の多い文書を速く開くため）。
// 読んだものは、文書を組み直したとき・戻ったときのために、使わなくなった後も 4 つまで残す
#include "mdv.h"
#include <stb_image.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

struct Image {
    Image *next;            // 覚えているもの（新しい順）
    int users;
    time_t time;
    char *path;
    int w, h;               // 出す大きさ（点）
    uint8_t *index;         // 点ごとの色の番号
    uint8_t (*color)[3];
    bool failed;
};

static Image *images;

Image *image_open(const char *path, int max_w, int max_h)
{
    int w, h, n;
    struct stat st;
    if (stat(path, &st) || !stbi_info(path, &w, &h, &n) || w < 1 || h < 1)
        return nullptr;
    double k = 1;
    if (w > max_w)
        k = (double)max_w / w;
    if (h * k > max_h)
        k = (double)max_h / h;
    w = w * k < 1 ? 1 : w * k;
    h = h * k < 1 ? 1 : h * k;
    for (Image *im = images; im; im = im->next) {
        if (im->w == w && im->h == h && im->time == st.st_mtime && !strcmp(im->path, path)) {
            im->users++;
            return im;
        }
    }
    Image *im = malloc(sizeof(Image));
    *im = (Image){.next = images, .users = 1, .time = st.st_mtime, .path = strdup(path), .w = w, .h = h};
    return images = im;
}

void image_free(Image *im)
{
    if (!im->path) {                // 描いたもの
        free(im->index);
        free(im->color);
        free(im);
        return;
    }
    im->users--;
    int unused = 0;
    for (Image **p = &images; (im = *p);) {
        if (im->users || ++unused <= 4) {
            p = &im->next;
            continue;
        }
        *p = im->next;
        free(im->path);
        free(im->index);
        free(im->color);
        free(im);
    }
}

// ---- 図を描く画像 ----
//
// 色は 64 段のグレー。CLEAR は描いていない点で、出さない（地が見える）

enum { CLEAR = 255 };               // 読んだ画像の色は 255 色までなので、この番号は使わない

Image *image_canvas(int w, int h)
{
    Image *im = malloc(sizeof(Image));
    if (!im)
        return nullptr;
    *im = (Image){.users = 1, .w = w, .h = h, .index = malloc((size_t)w * h), .color = calloc(256, 3)};
    if (!im->index || !im->color) {
        image_free(im);
        return nullptr;
    }
    memset(im->index, CLEAR, (size_t)w * h);
    for (int i = 0; i < 64; i++)
        memset(im->color[i], i * 4 + 2, 3);
    memset(im->color[CLEAR], term.back, 3);
    return im;
}

int im_width(const Image *im) { return im->w; }

void image_blend(Image *im, int x, int y, double gray, double cover)
{
    if (x < 0 || y < 0 || x >= im->w || y >= im->h || cover <= 0.02)
        return;
    uint8_t *p = &im->index[(size_t)y * im->w + x];
    double was = im->color[*p][0], now = was + (gray - was) * cover;
    *p = now < 0 ? 0 : now > 255 ? 63 : (int)now / 4;
}

int image_rows(const Image *im) { return (im->h + term.cell_h - 1) / term.cell_h; }

// ---- 縮める ----

static uint8_t *shrink(const uint8_t *src, int w, int h, int dw, int dh)    // RGBA → RGB。透ける所は白に重ねる
{
    uint8_t *dst = malloc((size_t)dw * dh * 3), *o = dst;
    for (int y = 0; dst && y < dh; y++) {
        int y0 = (int64_t)y * h / dh, y1 = (int64_t)(y + 1) * h / dh;
        y1 = y1 > y0 ? y1 : y0 + 1;
        for (int x = 0; x < dw; x++) {
            int x0 = (int64_t)x * w / dw, x1 = (int64_t)(x + 1) * w / dw;
            x1 = x1 > x0 ? x1 : x0 + 1;
            uint32_t r = 0, g = 0, b = 0, n = (x1 - x0) * (y1 - y0);
            for (int j = y0; j < y1; j++) {
                const uint8_t *p = src + ((size_t)j * w + x0) * 4;
                for (int i = x0; i < x1; i++, p += 4) {
                    uint32_t a = p[3], white = 255 - a;
                    r += white ? (p[0] * a) / 255 + white : p[0];
                    g += white ? (p[1] * a) / 255 + white : p[1];
                    b += white ? (p[2] * a) / 255 + white : p[2];
                }
            }
            *o++ = (r + n / 2) / n;
            *o++ = (g + n / 2) / n;
            *o++ = (b + n / 2) / n;
        }
    }
    return dst;
}

// ---- 256 色に減らす（中央値で分ける方法） ----

typedef struct { uint32_t n, sum[3]; } Bin;             // 各色 5 ビットのます。入った点の数と、色の合計
typedef struct { int from, to, axis; uint32_t n; int size; } Group;
static Bin *bin;
static uint16_t *order;                                 // 使っているますの番号

static int part(int b, int axis) { return b >> (10 - axis * 5) & 31; }

static void measure(Group *g)                           // いちばん広がっている色の向きと、分ける優先順
{
    int lo[3] = {31, 31, 31}, hi[3] = {0}, best = 0;
    g->n = 0;
    for (int i = g->from; i < g->to; i++) {
        g->n += bin[order[i]].n;
        for (int a = 0; a < 3; a++) {
            int v = part(order[i], a);
            lo[a] = v < lo[a] ? v : lo[a];
            hi[a] = v > hi[a] ? v : hi[a];
        }
    }
    for (int a = 1; a < 3; a++)
        best = hi[a] - lo[a] > hi[best] - lo[best] ? a : best;
    g->axis = best;
    g->size = hi[best] - lo[best];
}

static int sort_axis;
static int by_axis(const void *a, const void *b)
{
    return part(*(const uint16_t *)a, sort_axis) - part(*(const uint16_t *)b, sort_axis);
}

static bool few_colors(Image *im, const uint8_t *rgb, size_t n)     // 255 色までなら、そのままの色で
{
    enum { SIZE = 1024 };
    static uint32_t key[SIZE];
    static uint8_t value[SIZE];
    int count = 0;
    memset(key, 0, sizeof(key));
    for (size_t i = 0; i < n; i++, rgb += 3) {
        uint32_t k = (rgb[0] << 16 | rgb[1] << 8 | rgb[2]) + 1, h = k * 2654435761u >> 22;
        while (key[h] && key[h] != k)
            h = (h + 1) % SIZE;
        if (!key[h]) {
            if (count == 255)
                return false;
            key[h] = k;
            memcpy(im->color[count], rgb, 3);
            value[h] = count++;
        }
        im->index[i] = value[h];
    }
    return true;
}

static void reduce(Image *im, const uint8_t *rgb, size_t n)
{
    if (few_colors(im, rgb, n))
        return;
    static Group group[255];
    uint8_t *map = malloc(1 << 15);
    int used = 0, groups = 1;
    bin = calloc(1 << 15, sizeof(Bin));
    order = malloc((1 << 15) * sizeof(*order));
#define BIN(p) ((p)[0] >> 3 << 10 | (p)[1] >> 3 << 5 | (p)[2] >> 3)
    for (size_t i = 0; i < n; i++) {
        const uint8_t *p = rgb + i * 3;
        Bin *b = &bin[BIN(p)];
        b->n++;
        for (int a = 0; a < 3; a++)
            b->sum[a] += p[a];
    }
    for (int i = 0; i < 1 << 15; i++)
        if (bin[i].n)
            order[used++] = i;
    group[0] = (Group){.to = used};
    measure(&group[0]);
    while (groups < 255) {
        int best = -1;
        double score = 0;
        for (int i = 0; i < groups; i++) {
            double s = (double)group[i].n * group[i].size * group[i].size;
            if (s > score)
                score = s, best = i;
        }
        if (best < 0)
            break;
        Group *g = &group[best];
        sort_axis = g->axis;
        qsort(order + g->from, g->to - g->from, sizeof(*order), by_axis);
        uint32_t half = 0;
        int at = g->from;
        while (at < g->to - 1 && (half += bin[order[at]].n) < g->n / 2)
            at++;
        at += at == g->from || half <= g->n / 2;
        at = at >= g->to ? g->to - 1 : at;
        group[groups] = (Group){.from = at, .to = g->to};
        g->to = at;
        measure(g);
        measure(&group[groups++]);
    }
    for (int i = 0; i < groups; i++) {
        uint64_t sum[3] = {0}, count = 0;
        for (int k = group[i].from; k < group[i].to; k++) {
            Bin *b = &bin[order[k]];
            count += b->n;
            for (int a = 0; a < 3; a++)
                sum[a] += b->sum[a];
            map[order[k]] = i;
        }
        for (int a = 0; a < 3; a++)
            im->color[i][a] = count ? sum[a] / count : 0;
    }
    for (size_t i = 0; i < n; i++)
        im->index[i] = map[BIN(rgb + i * 3)];
    free(map);
    free(bin);
    free(order);
}

static bool load(Image *im)
{
    if (im->index || im->failed)
        return im->index;
    int w, h, n;
    uint8_t *src = stbi_load(im->path, &w, &h, &n, 4), *rgb = nullptr;
    if (src && (rgb = shrink(src, w, h, im->w, im->h))) {
        im->index = malloc((size_t)im->w * im->h);
        im->color = calloc(256, 3);
        if (im->index && im->color)
            reduce(im, rgb, (size_t)im->w * im->h);
    }
    free(rgb);
    stbi_image_free(src);
    im->failed = !im->index;
    return im->index;
}

// ---- 出す ----

static void put_run(int bits, int n)
{
    char s[16];
    if (n > 3)
        out(s, snprintf(s, sizeof(s), "!%d%c", n, '?' + bits));
    else
        while (n-- > 0)
            out(&(char){'?' + bits}, 1);
}

// Sixel: 縦 6 点ずつの帯を、色ごとに「どの点に打つか」の文字で並べる
static void draw_sixel(const Image *im, int top, int bottom)
{
    static uint8_t *bits[256];
    static int size, first[256], last[256];
    bool defined[256] = {};
    if (size < im->w) {
        size = im->w;
        for (int c = 0; c < 256; c++) {
            free(bits[c]);
            bits[c] = nullptr;
        }
    }
    outf("\033P0;1q\"1;1;%d;%d", im->w, bottom - top);
    for (int y = top; y < bottom; y += 6) {
        uint8_t list[256];
        bool seen[256] = {};
        int n = 0;
        for (int r = 0; r < 6 && y + r < bottom; r++) {
            const uint8_t *p = im->index + (size_t)(y + r) * im->w;
            for (int x = 0; x < im->w; x++) {
                int c = p[x];
                if (c == CLEAR)
                    continue;
                if (!seen[c]) {
                    seen[c] = true;
                    list[n++] = c;
                    bits[c] = bits[c] ? bits[c] : malloc(size);
                    memset(bits[c], 0, im->w);
                    first[c] = x;
                    last[c] = x;
                }
                bits[c][x] |= 1 << r;
                first[c] = x < first[c] ? x : first[c];
                last[c] = x > last[c] ? x : last[c];
            }
        }
        for (int i = 0; i < n; i++) {
            int c = list[i];
            const uint8_t *b = bits[c], *k = im->color[c];
            if (i)
                outs("$");
            if (defined[c])
                outf("#%d", c);
            else
                outf("#%d;2;%d;%d;%d", c, (k[0] * 100 + 127) / 255, (k[1] * 100 + 127) / 255, (k[2] * 100 + 127) / 255);
            defined[c] = true;
            put_run(0, first[c]);
            for (int x = first[c], e; x <= last[c]; x = e) {
                for (e = x + 1; e <= last[c] && b[e] == b[x]; e++)
                    ;
                put_run(b[x], e - x);
            }
        }
        if (y + 6 < bottom)
            outs("-");
    }
    outs("\033\\");
}

// (x,y) から row 行下へ。y が負なら、\0337 で覚えた位置の行から（-p のとき）
static void go(int x, int y, int row)
{
    if (y >= 0) {
        outf("\033[%d;%dH", y + row + 1, x + 1);
        return;
    }
    outs("\0338");
    if (row)
        outf("\033[%dB", row);
    if (x)
        outf("\033[%dC", x);
}

// 四角の中の平均の色。画像の外なら false
static bool average(const Image *im, int x0, int y0, int x1, int y1, int *color)
{
    uint32_t sum[3] = {0}, n = 0;
    for (int y = y0; y < y1 && y < im->h; y++)
        for (int x = x0; x < x1 && x < im->w; x++, n++)
            for (int a = 0; a < 3; a++)
                sum[a] += im->color[im->index[(size_t)y * im->w + x]][a];
    for (int a = 0; a < 3 && n; a++)
        color[a] = sum[a] / n;
    return n;
}

// 1 文字を上下 2 つの点として、「▀」の文字の色と地の色で出す
static void draw_blocks(const Image *im, int x, int y, int row, int n)
{
    int cols = (im->w + term.cell_w - 1) / term.cell_w;
    for (int r = row; r < row + n; r++) {
        go(x, y, r - row);
        for (int c = 0; c < cols; c++) {
            int k[2][3], x0 = c * term.cell_w, y0 = r * term.cell_h, half = term.cell_h / 2;
            average(im, x0, y0, x0 + term.cell_w, y0 + half, k[0]);
            outf("\033[38;2;%d;%d;%dm", k[0][0], k[0][1], k[0][2]);
            if (average(im, x0, y0 + half, x0 + term.cell_w, y0 + term.cell_h, k[1]))
                outf("\033[48;2;%d;%d;%dm", k[1][0], k[1][1], k[1][2]);
            else
                outs("\033[49m");
            outs("▀");
        }
        outs("\033[0m");
    }
}

void image_draw(Image *im, int x, int y, int row, int n)
{
    if (!load(im)) {
        go(x, y, 0);
        outf("[cannot read %s]", im->path);
        return;
    }
    if (term.gfx == G_BLOCKS) {
        draw_blocks(im, x, y, row, n);
        return;
    }
    int top = row * term.cell_h, bottom = (row + n) * term.cell_h;
    bottom = bottom > im->h ? im->h : bottom;
    go(x, y, 0);
    if (top < bottom)
        draw_sixel(im, top, bottom);
}
