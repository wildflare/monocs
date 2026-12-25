// 絵を描く: PSET・LINE・CIRCLE・PAINT・GET@・PUT@。描く先は vram（点ごとに色の番号）で、端末に出すのは gshow.c
#include "comp.h"
#include <math.h>

static uint8_t standard[640 * 400];     // SCREEN 0〜3 の分
uint8_t *vram = standard;
int gcols = 80, grows = 25, gwidth = 640;
int gheight = 200;
uint8_t palette[8] = {0, 1, 2, 3, 4, 5, 6, 7};
int gfx_fg = 7, gfx_bg;
static int last_x, last_y;          // 最後の点（STEP と、始点を省いた LINE が使う）

static inline void plot(int x, int y, int c)
{
    if ((unsigned)x < (unsigned)gwidth && (unsigned)y < (unsigned)gheight)
        vrow(y)[x] = c;
}

static void hline(int x0, int x1, int y, int c)     // x0 <= x1
{
    x0 = x0 < 0 ? 0 : x0;
    x1 = x1 >= gwidth ? gwidth - 1 : x1;
    if ((unsigned)y < (unsigned)gheight && x0 <= x1)
        memset(&vrow(y)[x0], c, x1 - x0 + 1);
}

void gfx_clear(void)
{
    memset(vram, gfx_bg, gwidth * gheight);
    show_dirty_all();
}

static void set_size(int cols, int rows, int tile)      // tile: 1 ますの縦の点の数
{
    static uint8_t *large;
    if (cols == gcols && rows == grows && rows * tile == gheight)
        return;
    show_erase();
    free(large);
    large = NULL;
    size_t size = (size_t)cols * 8 * rows * tile;
    bool ok = size <= sizeof(standard) || (large = malloc(size));
    if (!ok)
        cols = 80, rows = 25;
    vram = large ? large : standard;
    gcols = cols;
    grows = rows;
    gwidth = cols * 8;
    gheight = rows * tile;
    gfx_clear();
    if (!ok)
        err(E_MEMORY);
}

// SCREEN 番号: 0・1 は 640×200、2・3 は 640×400、4 は端末の大きさ（1 文字が 8×16 点。N88-BASIC にはない）。
// ほかの引数（ページなど）は使わない
void stmt_screen(void)
{
    if (ip->op != ',' && !at_end()) {
        int n = expr_range(0, 4), cols = 80, rows = 25;
        if (n == 4)
            show_window(&cols, &rows);
        set_size(cols < COLS_MAX ? cols : COLS_MAX, rows < ROWS_MAX ? rows : ROWS_MAX, n >= 2 ? 16 : 8);
    }
    while (accept(','))
        if (ip->op != ',' && !at_end())
            expr_int();
}

// ---- 引数 ----

static void coord(int *x, int *y)       // (x,y) か STEP(dx,dy)。最後の点も移す
{
    bool step = accept(K_STEP);
    expect('(');
    int a = expr_int();
    expect(',');
    int b = expr_int();
    expect(')');
    last_x = *x = step ? last_x + a : a;
    last_y = *y = step ? last_y + b : b;
}

// 「,色」。なければ（,, も）def
static int opt_color(int def)
{
    if (!accept(',') || ip->op == ',' || at_end())
        return def;
    return expr_range(0, 15) & 7;
}

static double opt_num(double def)
{
    if (!accept(',') || ip->op == ',' || at_end())
        return def;
    return expr_num();
}

static bool accept_name(const char *s)
{
    if (ip->op != T_VAR || strcmp(ip->n->s, s))
        return false;
    ip++;
    return true;
}

// ---- 点と線 ----

static void set_point(int x, int y, int c)
{
    plot(x, y, c);
    show_dirty(x, y, x, y);
}

void stmt_pset(bool set)
{
    int x, y;
    coord(&x, &y);
    set_point(x, y, opt_color(set ? gfx_fg : gfx_bg));
}

// native.c の直したプログラムから。色は -1 が PSET、-2 が PRESET の始めの色
void rt_pset(int x, int y, int c)
{
    last_x = x;
    last_y = y;
    set_point(x, y, c == -1 ? gfx_fg : c == -2 ? gfx_bg : c & 7);
}

static int point(int x, int y) { return (unsigned)x < (unsigned)gwidth && (unsigned)y < (unsigned)gheight ? vrow(y)[x] : -1; }
int rt_point(int x, int y) { return point(x, y); }

int gfx_point(void)
{
    expect('(');
    int x = expr_int();
    expect(',');
    int y = expr_int();
    expect(')');
    return point(x, y);
}

static unsigned style;                  // 線の模様（16 点の繰り返し。上のビットから）

static void draw_line(int x0, int y0, int x1, int y1, int c)
{
    int dx = abs(x1 - x0), dy = -abs(y1 - y0), sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1, e = dx + dy;
    show_dirty(x0, y0, x1, y1);
    for (;;) {
        if (style & 0x8000)
            plot(x0, y0, c);
        style = (style << 1 | style >> 15) & 0xFFFF;
        if (x0 == x1 && y0 == y1)
            return;
        int e2 = 2 * e;
        if (e2 >= dy)
            e += dy, x0 += sx;
        if (e2 <= dx)
            e += dx, y0 += sy;
    }
}

void stmt_line(void)                    // LINE [(x0,y0)]-(x1,y1)[,色][,B か BF][,模様]
{
    int x0 = last_x, y0 = last_y, x1, y1;
    if (ip->op != '-')
        coord(&x0, &y0);
    expect('-');
    coord(&x1, &y1);
    int c = opt_color(gfx_fg), box = 0;
    if (accept(',')) {
        box = accept_name("BF") ? 2 : accept_name("B") ? 1 : 0;
        if (!box && ip->op != ',')
            err(E_SYNTAX);
    }
    style = accept(',') ? expr_int() & 0xFFFF : 0xFFFF;
    if (box == 2) {
        int a = x0 < x1 ? x0 : x1, b = x0 < x1 ? x1 : x0, top = y0 < y1 ? y0 : y1, end = y0 < y1 ? y1 : y0;
        for (int y = top < 0 ? 0 : top; y <= end && y < gheight; y++)
            hline(a, b, y, c);
        show_dirty(x0, y0, x1, y1);
    } else if (box) {
        draw_line(x0, y0, x1, y0, c);
        draw_line(x1, y0, x1, y1, c);
        draw_line(x1, y1, x0, y1, c);
        draw_line(x0, y1, x0, y0, c);
    } else {
        draw_line(x0, y0, x1, y1, c);
    }
}

// ---- 円 ----

typedef struct { int cx, cy, color; double rx, ry, from, to; bool arc; } Ellipse;

// 中心から見た (dx,dy)（下が正）が、始まりから終わりまでの角の中か。角は右から左回り
static bool in_arc(const Ellipse *e, double dx, double dy)
{
    if (!e->arc)
        return true;
    double a = atan2(e->ry > 0 ? -dy / e->ry : 0, e->rx > 0 ? dx / e->rx : 0);
    if (a < 0)
        a += 2 * M_PI;
    return e->from <= e->to ? a >= e->from - 1e-9 && a <= e->to + 1e-9 : a >= e->from - 1e-9 || a <= e->to + 1e-9;
}

static void plot4(const Ellipse *e, int dx, int dy)
{
    for (int i = 0; i < 4; i++) {
        int x = i & 1 ? -dx : dx, y = i & 2 ? -dy : dy;
        if (in_arc(e, x, y))
            plot(e->cx + x, e->cy + y, e->color);
    }
}

static void outline(const Ellipse *e)
{
    double rx2 = e->rx * e->rx, ry2 = e->ry * e->ry, edge = sqrt(rx2 + ry2);
    // 傾きが 45 度より浅い所は x を、深い所は y を 1 つずつ進める。
    // 境目は切り上げて両方で描く（切り捨てると、半径 14 などで 1 点抜けて、PAINT が外へ漏れる）
    int nx = edge > 0 ? (int)ceil(rx2 / edge) : 0, ny = edge > 0 ? (int)ceil(ry2 / edge) : 0;
    for (int x = 0; x <= nx; x++)
        plot4(e, x, (int)lround(e->ry * sqrt(fmax(0, 1 - (e->rx > 0 ? x * x / rx2 : 0)))));
    for (int y = 0; y <= ny; y++)
        plot4(e, (int)lround(e->rx * sqrt(fmax(0, 1 - (e->ry > 0 ? y * y / ry2 : 0)))), y);
}

static void fill_ellipse(const Ellipse *e, int c)
{
    for (int dy = -(int)lround(e->ry); dy <= lround(e->ry); dy++) {
        double k = e->ry > 0 ? 1 - dy * dy / (e->ry * e->ry) : 1;
        int w = (int)lround(e->rx * sqrt(k > 0 ? k : 0));
        if (!e->arc) {
            hline(e->cx - w, e->cx + w, e->cy + dy, c);
        } else if ((unsigned)(e->cy + dy) < (unsigned)gheight) {
            for (int dx = -w; dx <= w; dx++)
                if ((dx || dy) && in_arc(e, dx, dy))
                    plot(e->cx + dx, e->cy + dy, c);
        }
    }
}

void stmt_circle(void)                  // CIRCLE (x,y),半径[,色][,始め][,終わり][,比率][,F[,塗る色]]
{
    Ellipse e = {0};
    coord(&e.cx, &e.cy);
    expect(',');
    double r = expr_num();
    if (!(r >= 0 && r <= 32767))
        err(E_ILLEGAL);
    e.color = opt_color(gfx_fg);
    double none = -100, from = opt_num(none), to = opt_num(none), ratio = opt_num(gheight == grows * 16 ? 1 : 0.5);
    if (!(ratio > 0))
        err(E_ILLEGAL);
    int fill = -1;
    if (accept(',')) {
        if (!accept_name("F"))
            err(E_SYNTAX);
        fill = opt_color(e.color);
    }
    e.rx = ratio <= 1 ? r : r / ratio;
    e.ry = ratio <= 1 ? r * ratio : r;
    e.arc = from != none || to != none;
    e.from = from == none ? 0 : fabs(from);     // 負の角は、中心からの線も引く（扇形）
    e.to = to == none ? 2 * M_PI : fabs(to);
    if (e.from > 6.2833 || e.to > 6.2833)       // 1 周（6.28319 と書けるように、少しゆるく）
        err(E_ILLEGAL);
    if (fill >= 0)
        fill_ellipse(&e, fill);
    outline(&e);
    show_dirty(e.cx - (int)e.rx - 1, e.cy - (int)e.ry - 1, e.cx + (int)e.rx + 1, e.cy + (int)e.ry + 1);
    style = 0xFFFF;
    for (int i = 0; i < 2; i++) {
        double a = i ? to : from;
        if (a != none && a < 0)
            draw_line(e.cx, e.cy, e.cx + (int)lround(e.rx * cos(-a)), e.cy - (int)lround(e.ry * sin(-a)), e.color);
    }
}

// ---- 塗る ----

void stmt_paint(void)                   // PAINT (x,y)[,塗る色][,境の色]
{
    int x, y;
    coord(&x, &y);
    int c = opt_color(gfx_fg), border = opt_color(c);
    if ((unsigned)x >= (unsigned)gwidth || (unsigned)y >= (unsigned)gheight || vrow(y)[x] == border)
        return;
    // 横に続く範囲ごとに塗り、上下の行の新しい範囲を積む。塗った所は done で見分ける（もとから塗る色の所も通るため）
    uint8_t *done = calloc(gwidth, gheight);
    if (!done)
        err(E_MEMORY);
    typedef struct { int16_t x, y; } Seed;
    int cap = 1024, n = 0, x0 = x, x1 = x, y0 = y, y1 = y;
    Seed *s = malloc(cap * sizeof(Seed));
    s[n++] = (Seed){x, y};
    while (n) {
        Seed p = s[--n];
        if (done[p.y * gwidth + p.x])
            continue;
        uint8_t *v = vrow(p.y), *d = done + p.y * gwidth;
        int a = p.x, b = p.x;
        while (a > 0 && v[a - 1] != border && !d[a - 1])
            a--;
        while (b < gwidth - 1 && v[b + 1] != border && !d[b + 1])
            b++;
        for (int k = -1; k <= 1; k += 2) {
            int q = p.y + k;
            if (q < 0 || q >= gheight)
                continue;
            bool in = false;
            for (int i = a; i <= b; i++) {
                bool open = vrow(q)[i] != border && !done[q * gwidth + i];
                if (open && !in) {
                    if (n == cap)
                        s = realloc(s, (cap *= 2) * sizeof(Seed));
                    s[n++] = (Seed){i, q};
                }
                in = open;
            }
        }
        memset(d + a, 1, b - a + 1);
        x0 = a < x0 ? a : x0;
        x1 = b > x1 ? b : x1;
        y0 = p.y < y0 ? p.y : y0;
        y1 = p.y > y1 ? p.y : y1;
    }
    free(s);
    for (int j = y0; j <= y1; j++)
        for (int i = x0; i <= x1; i++)
            if (done[j * gwidth + i])
                vrow(j)[i] = c;
    free(done);
    show_dirty(x0, y0, x1, y1);
}

// ---- 切り取りと貼り付け ----
//
// 配列に入れる形は N88-BASIC と同じ大きさ: 幅・高さ（2 バイトずつ）と、行ごとに 3 色分のビットの並び。
// 要る大きさは ((幅+7)\8)*高さ*3+4 バイト（整数の配列なら、その半分の個数）

typedef struct { int type, n; double *d; } Buffer;

static Buffer array_arg(void)           // 配列の名前か、始める要素 A%(i)
{
    if (ip->op != T_VAR)
        err(E_SYNTAX);
    Name *name = ip->n;
    int type = var_type(name, ip->type), at = 0;
    ip++;
    Array *a = name->arr[type];
    if (type == VT_STR)
        err(E_TYPE);
    if (!a)
        err(E_ILLEGAL);
    if (ip->op == '(') {
        ip--;
        at = (int)(parse_ref().d - a->d);
    }
    return (Buffer){type, a->total - at, a->d + at};
}

// 配列の i 番目のバイト。要素 1 つに、その型の大きさ（2・4・8 バイト）だけ入れる
static void buffer_io(const Buffer *b, uint8_t *bytes, int len, bool put)
{
    int size = b->type == VT_INT ? 2 : b->type == VT_SNG ? 4 : 8;
    if ((len + size - 1) / size > b->n)
        err(E_ILLEGAL);
    for (int i = 0; i < len; i += size) {
        int k = len - i < size ? len - i : size;
        double *d = &b->d[i / size];
        int16_t w = 0;
        uint32_t u = 0;
        if (put) {
            if (size == 8)
                *d = 0, memcpy(d, bytes + i, k);
            else if (size == 4)
                memcpy(&u, bytes + i, k), *d = u;
            else
                memcpy(&w, bytes + i, k), *d = w;
        } else {
            w = size == 2 ? (int16_t)*d : 0;
            u = size == 4 && *d >= 0 && *d <= 0xFFFFFFFFu ? (uint32_t)*d : 0;
            memcpy(bytes + i, size == 8 ? (void *)d : size == 4 ? (void *)&u : (void *)&w, k);
        }
    }
}

void stmt_get(void)                     // GET[@] (x0,y0)-(x1,y1),配列
{
    accept('@');
    int x0, y0, x1, y1;
    coord(&x0, &y0);
    expect('-');
    coord(&x1, &y1);
    expect(',');
    Buffer b = array_arg();
    int x = x0 < x1 ? x0 : x1, y = y0 < y1 ? y0 : y1, w = abs(x1 - x0) + 1, h = abs(y1 - y0) + 1;
    if (x < 0 || y < 0 || x + w > gwidth || y + h > gheight)
        err(E_ILLEGAL);
    int row = (w + 7) / 8, len = 4 + row * 3 * h;
    uint8_t *p = calloc(1, len);
    int16_t head[2] = {w, h};
    memcpy(p, head, 4);
    for (int j = 0; j < h; j++)
        for (int i = 0; i < w; i++)
            for (int k = 0; k < 3; k++)
                if (vrow(y + j)[x + i] >> k & 1)
                    p[4 + (j * 3 + k) * row + i / 8] |= 0x80 >> i % 8;
    int size = b.type == VT_INT ? 2 : b.type == VT_SNG ? 4 : 8;
    bool fits = (len + size - 1) / size <= b.n;
    if (fits)
        buffer_io(&b, p, len, true);
    free(p);
    if (!fits)
        err(E_ILLEGAL);
}

void stmt_put(void)                     // PUT[@] (x,y),配列[,PSET・PRESET・OR・AND・XOR]。画面の外は描かない
{
    accept('@');
    int x, y, op = K_XOR;
    coord(&x, &y);
    expect(',');
    Buffer b = array_arg();
    if (accept(',')) {
        op = ip++->op;
        if (op != K_PSET && op != K_PRESET && op != K_OR && op != K_AND && op != K_XOR)
            err(E_SYNTAX);
    }
    int16_t head[2];
    buffer_io(&b, (uint8_t *)head, 4, false);
    int w = head[0], h = head[1], row = (w + 7) / 8;
    if (w < 1 || h < 1 || w > COLS_MAX * 8 || h > ROWS_MAX * 16)
        err(E_ILLEGAL);
    int len = 4 + row * 3 * h;
    static uint8_t *p;                  // エラーで抜けても残るように
    if (!(p = realloc(p, len)))
        err(E_MEMORY);
    buffer_io(&b, p, len, false);
    for (int j = 0; j < h; j++) {
        for (int i = 0; i < w; i++) {
            if ((unsigned)(x + i) >= (unsigned)gwidth || (unsigned)(y + j) >= (unsigned)gheight)
                continue;
            int c = 0;
            for (int k = 0; k < 3; k++)
                c |= (p[4 + (j * 3 + k) * row + i / 8] >> (7 - i % 8) & 1) << k;
            uint8_t *v = &vrow(y + j)[x + i];
            *v = op == K_PSET ? c : op == K_PRESET ? c ^ 7 : op == K_OR ? *v | c : op == K_AND ? *v & c : *v ^ c;
        }
    }
    show_dirty(x, y, x + w - 1, y + h - 1);
}
