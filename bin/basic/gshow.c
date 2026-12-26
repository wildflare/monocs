// 絵を端末に出す。画面をます目（1 文字ずつ）に分け、変わったますだけを、Sixel（本物の点）か点字の文字で送る
//
// N88-BASIC の画面は文字と絵が別々で、文字が手前に重なる。端末は 1 枚なので、
//   - 端末に文字を書くと、そのますの絵は消える → 空白を書いたますは、絵を出し直す
//   - 絵を出すと、そのますの文字は隠れる → 文字のあるますは、絵の後に文字を書き直す
//   - 画面が上に送られると絵も一緒に動く → 絵を出し直す
// として近づける。そのために、BASIC が書いた文字とカーソルの位置を cells に写しておく。
#include "basic.h"
#include <sys/ioctl.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>
#include <wchar.h>

typedef struct { uint32_t c; uint8_t fg, bg; } Cell;    // c: 0 は何もない、WIDE は全角の右半分
#define WIDE 0xFFFFFFFF

static Cell *cells;
static int cols, rows, cx, cy;
static bool known;                      // cells とカーソルの位置が端末と合っている
static uint8_t fg = 7, bg;

static bool dirty[ROWS_MAX][COLS_MAX], shown[ROWS_MAX][COLS_MAX];       // 出し直すます、端末に絵が出ているます
static bool any_dirty, used;                    // used: 絵の文を使った（それまでは何もしない）
static enum { ASK, NONE, SIXEL, BRAILLE } mode;
static int cell_w = 10, cell_h = 20;            // 端末の 1 文字の大きさ（Sixel の点で）
static bool cell_told;                          // それを端末が答えた

// ---- 送るもの ----

static char *out;
static int out_len, out_cap;

static char *room(int n)
{
    if (out_len + n > out_cap) {
        out_cap = (out_len + n) * 2;
        out = realloc(out, out_cap);
    }
    return out + out_len;
}

static void put(const char *s)
{
    int n = strlen(s);
    memcpy(room(n), s, n);
    out_len += n;
}

#define putf(...) (room(64), out_len += snprintf(out + out_len, 64, __VA_ARGS__))

// ---- 文字の画面の写し ----

static void mark_all(void)
{
    if (!used)
        return;
    memset(dirty, 1, sizeof(dirty));
    any_dirty = true;
}

static void line_feed(void)
{
    if (cy < rows - 1) {
        cy++;
        return;
    }
    memmove(cells, cells + cols, (rows - 1) * cols * sizeof(Cell));
    memset(cells + (rows - 1) * cols, 0, cols * sizeof(Cell));
    memmove(shown[0], shown[1], (grows - 1) * COLS_MAX);
    if (rows <= grows)
        memset(shown[rows - 1], 0, COLS_MAX);
    mark_all();
}

static void write_cell(int x, int y, uint32_t c)
{
    cells[y * cols + x] = (Cell){c, fg, bg};
    if (x < gcols && y < grows && used) {
        shown[y][x] = false;
        if (c == ' ')
            dirty[y][x] = any_dirty = true;
    }
}

static bool ready(void);

void show_text(const char *s, int len)
{
    if (!known && (!used || !ready()))      // 絵を使わないプログラムでは、端末に何も聞かない
        return;
    for (int i = 0; i < len;) {
        int n = 1, u = (unsigned char)s[i] < 0x80 ? s[i] : utf8_decode(s + i, &n);
        i += n;
        if (u < ' ') {
            if (u == '\n')
                line_feed();
            if (u == '\n' || u == '\r')
                cx = 0;
            continue;
        }
        int w = u < 0x7F ? 1 : wcwidth(u);
        if (w <= 0)
            continue;
        if (cx + w > cols) {            // 端末は、右端まで書いた次の文字で折り返す
            cx = 0;
            line_feed();
        }
        write_cell(cx, cy, u);
        if (w == 2)
            write_cell(cx + 1, cy, WIDE);
        cx += w;
    }
}

void show_typed(const char *s, int len)
{
    if (known)
        show_text(s, len);
}

void show_move(int x, int y)
{
    if (!known)
        return;
    cx = x < cols ? x : cols - 1;
    if (y >= 0)
        cy = y < rows ? y : rows - 1;
}

void show_color(int f, int b)
{
    fg = f >= 0 ? f : fg;
    bg = b >= 0 ? b : bg;
}

void show_clear_text(void)
{
    memset(shown, 0, sizeof(shown));
    mark_all();
    if (!known)
        return;
    memset(cells, 0, cols * rows * sizeof(Cell));
    cx = cy = 0;
}

void show_unknown(void) { known = false; }

// ---- 端末に聞く ----

// 答え（ESC [ … 終わりの文字）を buf に集める。間に打たれたキーは戻しておく
bool ask_term(const char *query, char last, char *buf, int size)
{
    fputs(query, stdout);
    int n = 0, c;
    bool in = false;
    while ((c = read_key(1000)) >= 0) {
        if (!in && c != 0x1B) {
            unread_key(c);
            continue;
        }
        in = true;
        if (n < size - 1)
            buf[n++] = c;
        buf[n] = '\0';
        if (c == last)
            return true;
        if (c >= 0x40 && c != '[')      // ほかの答えの終わり
            in = false;
    }
    return false;
}

static void ask_cursor(void)
{
    char buf[64], *p;
    int y = 0, x = 0;
    if (isatty(0) && isatty(1) && ask_term("\033[6n", 'R', buf, sizeof(buf)) && (p = strrchr(buf, '[')) && sscanf(p, "[%d;%d", &y, &x) == 2)
        cx = x - 1, cy = y - 1;
}

void show_window(int *w, int *h)
{
    struct winsize ws = {0};
    if (ioctl(1, TIOCGWINSZ, &ws) < 0 || ws.ws_col < 2 || ws.ws_row < 2)
        ws = (struct winsize){.ws_row = 25, .ws_col = 80};
    *w = ws.ws_col;
    *h = ws.ws_row;
}

// 端末の大きさ・カーソルの位置を合わせる。変わっていなければ何もしない
static void sync_screen(void)
{
    int w, h;
    show_window(&w, &h);
    if (known && w == cols && h == rows)
        return;
    cols = w;
    rows = h;
    free(cells);
    cells = calloc(cols * rows, sizeof(Cell));
    ask_cursor();
    cx = cx >= cols ? cols - 1 : cx;
    cy = cy >= rows ? rows - 1 : cy;
    known = true;
    mark_all();
}

static void choose_mode(void)
{
    // Sixel を出せるか（DA1 の答えの 4）と、1 文字の大きさを聞く。環境変数 BASIC_GRAPHICS（sixel・braille・none）で
    // 決めることもできる（端末でない所へも出す）
    char buf[128];
    bool tty = isatty(0) && isatty(1);
    mode = tty ? BRAILLE : NONE;
    if (tty && ask_term("\033[16t\033[c", 'c', buf, sizeof(buf))) {
        char *da = strstr(buf, "[?"), *size = strstr(buf, "[6;");
        int h, w;
        for (char *p = da; p; p = strpbrk(p + 2, ";"))
            if (p != da && atoi(p + 1) == 4)
                mode = SIXEL;
        if (size && sscanf(size, "[6;%d;%dt", &h, &w) == 2 && h >= 4 && h <= 100 && w >= 2 && w <= 60)
            cell_h = h, cell_w = w, cell_told = true;
    }
    const char *e = getenv("BASIC_GRAPHICS");
    if (e)
        mode = !strcmp(e, "sixel") ? SIXEL : !strcmp(e, "none") ? NONE : BRAILLE;
}

bool show_cell_size(int *w, int *h)
{
    if (mode == ASK)
        choose_mode();
    *w = cell_w;
    *h = cell_h;
    return cell_told;
}

// 端末に絵を出せるなら、大きさと位置を合わせて true
static bool ready(void)
{
    static bool busy;
    if (busy)
        return false;
    busy = true;
    if (mode == ASK)
        choose_mode();
    if (mode != NONE)
        sync_screen();
    busy = false;
    return mode != NONE;
}

void cursor_pos(int *x, int *y)
{
    if (isatty(0) && isatty(1))
        sync_screen();
    *x = cx;
    *y = cy;
}

int show_end(void)
{
    int last = -1;                      // 絵か文字のある、いちばん下の行
    bool picture = false;
    for (int y = 0; known && y < rows; y++) {
        bool here = y < grows && memchr(shown[y], 1, gcols);
        picture |= here;
        for (int x = 0; x < cols && !here; x++)
            here = cells[y * cols + x].c && cells[y * cols + x].c != ' ';
        last = here ? y : last;
    }
    return picture ? last + 1 : -1;
}

// ---- 変わった所 ----

void show_dirty(int x0, int y0, int x1, int y1)
{
    int h = gheight / grows, t;
    if (x0 > x1)
        t = x0, x0 = x1, x1 = t;
    if (y0 > y1)
        t = y0, y0 = y1, y1 = t;
    if (x1 < 0 || y1 < 0 || x0 >= gwidth || y0 >= gheight)
        return;
    x0 = x0 < 0 ? 0 : x0 / 8;
    y0 = y0 < 0 ? 0 : y0 / h;
    x1 = x1 >= gwidth ? gcols - 1 : x1 / 8;
    y1 = y1 >= gheight ? grows - 1 : y1 / h;
    for (int y = y0; y <= y1; y++)
        memset(&dirty[y][x0], 1, x1 - x0 + 1);
    any_dirty = true;
    if (!used) {
        used = true;
        ready();
    }
}

void show_dirty_all(void) { show_dirty(0, 0, gwidth - 1, gheight - 1); }

static bool erasing;

static bool tile_blank(int tx, int ty)
{
    if (erasing)
        return true;
    int h = gheight / grows;
    uint64_t or = 0, v;
    for (int y = 0; y < h; y++) {
        memcpy(&v, vrow(ty * h + y) + tx * 8, 8);
        or |= v;
    }
    if (!or)
        return palette[0] == 0;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < 8; x++)
            if (palette[vrow(ty * h + y)[tx * 8 + x]])
                return false;
    return true;
}

// ---- Sixel ----
//
// 縦 6 点ずつの帯を、色ごとに「どの点に打つか」の文字（? + 6 ビット）で並べる。!n は繰り返し、$ は帯の頭へ、- は次の帯

static void put_run(int bits, int n)
{
    if (n > 3) {
        putf("!%d%c", n, '?' + bits);
    } else {
        char *p = room(4);
        for (int i = 0; i < n; i++)
            p[i] = '?' + bits;
        out_len += n;
    }
}

// 端末の点 i（1 ますに n 個）が、絵のどの点から始まるか
static int source(int i, int n, int size) { return i / n * size + i % n * size / n; }

static void sixel_rect(int x0, int y0, int x1, int y1)      // ますの範囲（両端を含む）
{
    // 帯が画面の下にはみ出すと、端末は画面を上に送ってしまう。いちばん下の行は、収まる高さに縮めて別に送る
    bool bottom = y1 == rows - 1;
    if (bottom && y1 > y0) {
        sixel_rect(x0, y0, x1, y1 - 1);
        y0 = y1;
    }
    static uint8_t *bits[8];
    static uint16_t *sx;
    static int size;
    int w = (x1 - x0 + 1) * cell_w, h = (y1 - y0 + 1) * cell_h, th = gheight / grows;
    int row_h = bottom && cell_h >= 6 ? cell_h / 6 * 6 : cell_h;     // 1 行の高さ
    h = bottom ? row_h : h;
    if (w >= size) {
        size = w + 1;
        sx = realloc(sx, size * sizeof(*sx));
        for (int c = 0; c < 8; c++)
            bits[c] = realloc(bits[c], size);
    }
    for (int i = 0; i <= w; i++)
        sx[i] = x0 * 8 + source(i, cell_w, 8);
    putf("\033[%d;%dH\033P0;1q\"1;1;%d;%d", y0 + 1, x0 + 1, w, h);
    int defined = 0;
    for (int y = 0; y < h; y += 6) {
        int seen = 0;
        for (int c = 0; c < 8; c++)
            memset(bits[c], 0, w);
        for (int r = 0; r < 6 && y + r < h; r++) {
            int a = y0 * th + source(y + r, row_h, th), b = y0 * th + source(y + r + 1, row_h, th);
            for (int x = 0; x < w; x++) {
                int c = palette[vrow(a)[sx[x]]];
                // 縮めるときは、細い線が消えないように、重なる点のうち黒でないものを取る
                if (!c && (b > a + 1 || sx[x + 1] > sx[x] + 1))
                    for (int j = a; j < b && !c; j++)
                        for (int i = sx[x]; i < sx[x + 1] && !c; i++)
                            c = palette[vrow(j)[i]];
                bits[c][x] |= 1 << r;
                seen |= 1 << c;
            }
        }
        bool first = true;
        for (int c = 0; c < 8; c++) {
            if (!(seen >> c & 1))
                continue;
            if (!first)
                put("$");
            first = false;
            if (!(defined >> c & 1))
                putf("#%d;2;%d;%d;%d", c, c & 2 ? 100 : 0, c & 4 ? 100 : 0, c & 1 ? 100 : 0);
            else
                putf("#%d", c);
            defined |= 1 << c;
            int end = w;
            while (end && !bits[c][end - 1])
                end--;
            for (int x = 0, n; x < end; x += n) {
                for (n = 1; x + n < end && bits[c][x + n] == bits[c][x]; n++)
                    ;
                put_run(bits[c][x], n);
            }
        }
        if (y + 6 < h)
            put("-");
    }
    put("\033\\");
}

// need のますを四角にまとめて出す（横に続くもの、上の行と同じ幅のもの）。多すぎれば全部を囲む 1 つに
static void sixel_tiles(bool need[ROWS_MAX][COLS_MAX])
{
    enum { MAX = 24 };
    struct { int x0, y0, x1, y1; } r[MAX + 1], all = {gcols, grows, -1, -1};
    int n = 0;
    for (int y = 0; y < grows; y++) {
        for (int x = 0; x < gcols; x++) {
            if (!need[y][x])
                continue;
            int e = x;
            while (e + 1 < gcols && need[y][e + 1])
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
        for (int y = all.y0; y <= all.y1; y++)
            memset(&need[y][all.x0], 1, all.x1 - all.x0 + 1);       // 間の文字も書き直すように
        r[0].x0 = all.x0, r[0].x1 = all.x1, r[0].y0 = all.y0, r[0].y1 = all.y1;
        n = 1;
    }
    for (int i = 0; i < n; i++)
        sixel_rect(r[i].x0, r[i].y0, r[i].x1, r[i].y1);
}

// ---- 文字で出すます ----

static uint32_t braille(int tx, int ty, int *color)     // 1 ますを横 2 × 縦 4 の点に。色はいちばん多いもの
{
    static const uint8_t dot[4][2] = {{0x01, 0x08}, {0x02, 0x10}, {0x04, 0x20}, {0x40, 0x80}};
    int h = gheight / grows, count[8] = {0}, bits = 0;
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < 8; x++) {
            int c = palette[vrow(ty * h + y)[tx * 8 + x]];
            if (c) {
                bits |= dot[y * 4 / h][x / 4];
                count[c]++;
            }
        }
    }
    *color = 7;
    for (int c = 6; c; c--)
        if (count[c] > count[*color])
            *color = c;
    return 0x2800 + bits;
}

static int pen_x, pen_y, pen_fg, pen_bg;

static void put_cell(int x, int y, uint32_t c, int f, int b)
{
    static const uint8_t ansi[8] = {0, 4, 1, 5, 2, 6, 3, 7};
    if (x != pen_x || y != pen_y)
        putf("\033[%d;%dH", y + 1, x + 1);
    if (f != pen_fg)
        putf("\033[%dm", f == 7 ? 39 : 90 + ansi[f]);
    if (b != pen_bg)
        putf("\033[%dm", b == 0 ? 49 : 40 + ansi[b]);
    out_len += utf8_encode(room(4), c);
    pen_x = x + (c < 0x7F || (c >= 0x2800 && c < 0x2900) ? 1 : wcwidth(c));
    pen_y = y;
    pen_fg = f;
    pen_bg = b;
}

// ますの文字を書く。なければ点字か空白（空白を書くと、端末のそのますの絵が消える）
static void put_tile(int x, int y, bool picture)
{
    const Cell *c = &cells[y * cols + x];
    if (c->c == WIDE && x)
        c--, x--;
    if (c->c && c->c != ' ' && c->c != WIDE) {
        put_cell(x, y, c->c, c->fg, c->bg);
    } else if (picture) {
        int color;
        uint32_t b = braille(x, y, &color);
        put_cell(x, y, b, color, c->c ? c->bg : 0);
    } else {
        put_cell(x, y, ' ', 7, c->c ? c->bg : 0);
    }
}

void show_flush(bool now)
{
    static int64_t last;
    if (!any_dirty || mode == NONE)
        return;
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    int64_t t = ts.tv_sec * 1000LL + ts.tv_nsec / 1000000;
    if (!now && t - last < 30)
        return;
    if (!ready())
        return;
    any_dirty = false;
    static bool need[ROWS_MAX][COLS_MAX], text[ROWS_MAX][COLS_MAX];         // Sixel で出すます、文字で出すます
    bool picture = false;
    out_len = 0;
    // カーソルの位置と色を覚えて、終わったら戻す。?2026 は、終わるまで画面を変えない印（知らない端末は無視する）
    put("\033[?2026h\0337");
    memset(need, 0, sizeof(need));
    memset(text, 0, sizeof(text));
    for (int y = 0; y < grows && y < rows; y++) {
        for (int x = 0; x < gcols && x < cols; x++) {
            if (!dirty[y][x])
                continue;
            bool blank = tile_blank(x, y);
            if (blank)
                text[y][x] = shown[y][x];
            else if (mode == SIXEL)
                need[y][x] = picture = true;
            else
                text[y][x] = true;
            shown[y][x] = !blank;
        }
    }
    memset(dirty, 0, sizeof(dirty));
    if (picture)
        sixel_tiles(need);
    pen_x = pen_y = pen_fg = pen_bg = -1;
    for (int y = 0; y < grows && y < rows; y++) {
        for (int x = 0; x < gcols && x < cols; x++) {
            uint32_t c = cells[y * cols + x].c;
            if (text[y][x] || (need[y][x] && c && c != ' '))
                put_tile(x, y, text[y][x] && shown[y][x]);
        }
    }
    put("\0338\033[?2026l");
    if (out_len > 20)
        fwrite(out, 1, out_len, stdout);
    if (now)
        fflush(stdout);
    clock_gettime(CLOCK_MONOTONIC, &ts);            // 送るのを待った時間も含めて、次まで空ける
    last = ts.tv_sec * 1000LL + ts.tv_nsec / 1000000;
}

void show_erase(void)
{
    erasing = true;
    mark_all();
    show_flush(true);
    erasing = false;
}
