// 画面: 行を出す、キーで動かす、リンクをたどる、探す、なぞってコピーする。画面は curses を使わず、直接書く（画像の Sixel と一緒に送るため）
#include "mdv.h"
#include <errno.h>
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <wchar.h>
#include <wctype.h>

Term term = {.cols = 80, .rows = 25, .cell_w = 10, .cell_h = 20, .back = 12};
static int asked_width;             // -w

// ---- 出力 ----

static char *obuf;
static size_t olen, ocap;

void out(const char *s, size_t n)
{
    if (olen + n > ocap) {
        ocap = (olen + n) * 2 + 4096;
        obuf = realloc(obuf, ocap);
        if (!obuf)
            _exit(1);
    }
    memcpy(obuf + olen, s, n);
    olen += n;
}

void outs(const char *s) { out(s, strlen(s)); }

void outf(const char *fmt, ...)
{
    char s[1024];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(s, sizeof(s), fmt, ap);
    va_end(ap);
    out(s, n < (int)sizeof(s) ? n : (int)sizeof(s) - 1);
}

void out_char(uint32_t c)
{
    char s[4];
    out(s, utf8_put(s, c));
}

void out_flush(void)
{
    tty_write(obuf, olen);
    olen = 0;
}

// ---- 端末 ----

void term_size(void)
{
    int cols = 0, rows = 0;
    tty_size(&cols, &rows);
    if (cols >= 20 && rows >= 4)
        term.cols = cols, term.rows = rows;
    term.full = term.cols - 2 * term.margin - term.bar;
    term.width = asked_width ? asked_width : term.full;
    if (!term.margin && asked_width)            // 続けて出すときは、表も頼まれた幅に
        term.full = asked_width;
    term.width = term.margin && term.width > term.full ? term.full : term.width;
}

// Sixel を出せるか（DA1 の答えの 4）、1 文字の大きさ、地の色（OSC 11。答えがなければ、暗いとみなす）
static void ask_terminal(void)
{
    char s[256] = "";
    int n = 0, c, h, w;
    unsigned r, g, b;
    term.gfx = G_BLOCKS;
    outs("\033]11;?\033\\\033[16t\033[c");
    out_flush();
    while (((c = tty_key(1000)) >= 0 || c == KEY_RESIZED) && n < (int)sizeof(s) - 1 && !(c == 'c' && strstr(s, "\033[?"))) {     // 色の答えにも c がある
        if (c == KEY_RESIZED)
            term_size();
        else
            s[n++] = c;
        s[n] = '\0';
    }
    char *bg = strstr(s, "rgb:");
    if (bg && sscanf(bg, "rgb:%2x%*[0-9a-fA-F]/%2x%*[0-9a-fA-F]/%2x", &r, &g, &b) == 3)
        term.back = (r * 3 + g * 6 + b) / 10;
    char *da = strstr(s, "[?"), *size = strstr(s, "[6;");
    for (char *p = da; p; p = strpbrk(p + 2, ";"))
        if (p != da && atoi(p + 1) == 4)
            term.gfx = G_SIXEL;
    if (size && sscanf(size, "[6;%d;%dt", &h, &w) == 2 && h >= 6 && h <= 100 && w >= 3 && w <= 60)
        term.cell_h = h, term.cell_w = w;
}

bool term_init(bool screen)
{
    asked_width = term.width > 0 ? term.width : 0;
    term.margin = term.bar = screen && tty_screen();
    term_size();
    const char *e = getenv("MDV_GRAPHICS");
    bool tty = tty_screen(), keys = false;
    if (tty) {
        keys = tty_open();
        if (keys) {
            tty_raw(true);
            ask_terminal();
            if (!screen)
                tty_raw(false);
        }
    }
    if (e)
        term.gfx = !strcmp(e, "sixel") ? G_SIXEL : !strcmp(e, "blocks") ? G_BLOCKS : G_NONE;
    return tty && (keys || !screen);
}

// ---- 1 行を出す ----

static void put_attr(int attr)
{
    // 使うのは白黒とグレーだけ（256 色の番号）。本文は見出しより少し目立たなくする。コードは地の色も決める
    static const char *const color[2][COLOR_MASK + 1] = {
        {[C_TEXT] = ";38;5;250", [C_HEAD] = ";38;5;255", [C_CODE] = ";38;5;252;48;5;239", [C_BLOCK] = ";38;5;250;48;5;236",
         [C_DIM] = ";38;5;244", [C_QUOTE] = ";38;5;244", [C_MARK] = ";38;5;244", [C_SHADE] = ";38;5;240"},
        {[C_TEXT] = ";38;5;240", [C_HEAD] = ";38;5;232", [C_CODE] = ";38;5;238;48;5;253", [C_BLOCK] = ";38;5;240;48;5;255",
         [C_DIM] = ";38;5;245", [C_QUOTE] = ";38;5;245", [C_MARK] = ";38;5;245", [C_SHADE] = ";38;5;250"}};
    const char *c = color[term.back > 128][attr & COLOR_MASK];
    outf("\033[0%s%s%s%s%s%sm", attr & BOLD ? ";1" : "", attr & ITALIC ? ";3" : "", attr & UNDER ? ";4" : "",
         attr & REVERSE ? ";7" : "", attr & STRIKE ? ";9" : "", c ? c : "");
}

static bool web(const char *s) { return !strncmp(s, "http://", 7) || !strncmp(s, "https://", 8); }

// mark[i] が真の文字と、リンク sel は反転する。画面では、入りきらない分（狭い窓の表）を切る
static void put_chars(const Doc *d, const Line *l, const bool *mark, int sel, bool color)
{
    int attr = -1, link = -1, room = term.margin ? term.cols - term.margin - term.bar : INT_MAX;
    for (int i = 0; i < l->n && (room -= l->ch[i].w) >= 0; i++) {
        Ch c = l->ch[i];
        if (color) {
            int a = (c.attr & ~(TAB | NOCOPY)) ^ ((mark && mark[i]) || (sel >= 0 && c.link == sel) ? REVERSE : 0);
            if (c.link != link) {               // 端末が Ctrl+クリックなどで開けるように（OSC 8）
                bool was = link >= 0 && web(d->link[link]), now = c.link >= 0 && web(d->link[c.link]);
                if (was || now) {
                    outs("\033]8;;");
                    if (now)
                        outs(d->link[c.link]);
                    outs("\033\\");
                }
                link = c.link;
            }
            if (a != attr)
                put_attr(a);
            attr = a;
        }
        out_char(c.c);
    }
    if (link >= 0 && web(d->link[link]))
        outs("\033]8;;\033\\");
    if (attr >= 0)
        outs("\033[0m");
}

void print_doc(Doc *d, bool color)
{
    for (int i = 0; i < d->nline; i++) {
        Line l = d->line[i];
        while (!color && l.n && l.ch[l.n - 1].c == ' ')
            l.n--;
        if (l.image < 0) {
            put_chars(d, &l, nullptr, -1, color);
            outs("\n");
            continue;
        }
        int rows = image_rows(d->image[l.image]);
        for (int k = 0; k < rows; k++) {        // 先に行を空けておき、上へ戻って描く
            put_chars(d, &d->line[i + k], nullptr, -1, color);
            outs("\n");
        }
        outf("\033[%dA\0337", rows);
        image_draw(d->image[l.image], l.at, -1, 0, rows);
        outf("\0338\033[%dB", rows);
        i += rows - 1;
    }
    out_flush();
}

// ---- 開いている文書 ----

typedef struct { char *path, *text; size_t len; char *note; } Source;   // note: 目次・説明の題名。path は読んだファイル
typedef struct { Source *src; int pos, top, sel; } Page;                // 戻るときのために覚える
static Page *page;
static int npage;
static Doc *doc;
static int top, sel = -1;
static bool picked, picking;         // 選んだ文字がある、マウスでなぞっている
static Range pick;
static int edge;                    // なぞったまま、画面の端で止まっている向き（-1・1）。送る時刻は hold_at
static char message[200];
static uint32_t pattern[128];
static bool backward;

static int height(void) { return term.rows - 1; }
static int max_top(void) { return doc->nline > height() ? doc->nline - height() : 0; }

static void layout(void)            // 今の文書を、今の幅で組み直す
{
    Source *s = page[npage - 1].src;
    if (doc)
        doc_free(doc);
    doc = render(s->text, s->len, s->path);
    picked = picking = false;
    edge = 0;
}

static int line_at(int pos)         // pos 文字目のある行
{
    int i = 0;
    while (i + 1 < doc->nline && doc->line[i + 1].pos <= pos)
        i++;
    return i;
}

static void open_page(Source *s)
{
    if (npage) {
        Page *p = &page[npage - 1];
        p->pos = top < doc->nline ? doc->line[top].pos : 0;
        p->top = top;
        p->sel = sel;
    }
    page = grow(page, npage, sizeof(Page));
    page[npage++] = (Page){.src = s, .sel = -1};
    top = 0;
    sel = -1;
    layout();
}

static void drop_page(void)
{
    Source *s = page[--npage].src;
    bool used = false;
    for (int i = 0; i < npage; i++)
        used |= page[i].src == s;
    if (!used) {
        free(s->path);
        free(s->text);
        free(s->note);
        free(s);
    }
}

static bool go_back(void)
{
    if (npage < 2)
        return false;
    drop_page();
    int width = term.width;
    layout();
    Page *p = &page[npage - 1];
    top = width == term.width ? p->top : line_at(p->pos);
    sel = p->sel;
    return true;
}

static bool go_anchor(const char *name)
{
    char *want = resolve(nullptr, name);        // %E3… を戻す
    int at = -1;
    for (int i = 0; i < doc->nanchor && at < 0; i++)
        if (!strcasecmp(doc->anchor[i].name, want))
            at = doc->anchor[i].line;
    free(want);
    if (at < 0) {
        snprintf(message, sizeof(message), "No heading: #%s", name);
        return false;
    }
    top = at;
    return true;
}

static void open_note(const char *title, char *text)
{
    const char *path = page[npage - 1].src->path;
    Source *s = malloc(sizeof(Source));
    *s = (Source){path ? strdup(path) : nullptr, text, strlen(text), strdup(title)};
    open_page(s);
}

static void open_contents(void)
{
    if (page[npage - 1].src->note) {
        go_back();
        return;
    }
    if (!doc->nheading) {
        strcpy(message, "No headings");
        return;
    }
    size_t room = 32;
    for (int i = 0; i < doc->nheading; i++)
        room += strlen(doc->heading[i].title) * 2 + strlen(doc->anchor[doc->heading[i].anchor].name) + 32;
    char *text = malloc(room), *w = text + sprintf(text, "# Contents\n\n");
    int now = 0, line = top, low = 6;
    for (int i = 0; i < doc->nheading; i++)
        low = doc->heading[i].level < low ? doc->heading[i].level : low;
    for (int i = 0; i < doc->nheading; i++) {
        Heading *h = &doc->heading[i];
        now = doc->anchor[h->anchor].line <= line ? i : now;
        w += sprintf(w, "%*s- [", (h->level - low) * 2, "");
        for (const char *p = h->title; *p; p++) {
            if (strchr("\\`*_{}[]()<>#+-.!|~&", *p))
                *w++ = '\\';
            *w++ = *p;
        }
        w += sprintf(w, "](<#%s>)\n", doc->anchor[h->anchor].name);
    }
    open_note("contents", text);
    sel = now < doc->nlink ? now : -1;          // 今いる見出しを選んでおく
}

static const char help[] =
    "# mdv\n\n"
    "| Key | Action |\n|---|---|\n"
    "| `Space` `f` `PgDn` | Next page |\n| `b` `PgUp` | Previous page |\n| `d` `u` | Half a page down, up |\n"
    "| `j` `k` `↓` `↑` | One line down, up |\n| `g` `G` `Home` `End` | Top, bottom |\n"
    "| `Tab` `Shift-Tab` | Select the next, previous link |\n| `Enter` | Open the selected link (or click it) |\n"
    "| `Backspace` `←` | Go back (or click `[< Back]`) |\n| `t` | Table of contents |\n"
    "| `/` `?` `n` `N` | Search forward, backward, next, previous |\n| Wheel, scroll bar | Scroll |\n| Drag | Copy the text (`Shift` + drag: select as the terminal does) |\n| Double-click | Copy the whole code block |\n| `r` `Ctrl-L` | Reload the file, redraw |\n| `Esc` | Clear the selection, go back, or quit |\n| `q` | Quit |\n\n"
    "## Charts\n\n"
    "A code block marked `mermaid` is drawn as a chart: `pie`, or `xychart-beta` with `bar` and `line`. "
    "A program can print one and pipe it in:\n\n"
    "```\n./myprog | mdv\n```\n\n"
    "````\n```mermaid\nxychart-beta\n    title \"Sales\"\n    x-axis [Jan, Feb, Mar]\n    bar [50, 60, 75]\n```\n````\n\n"
    "Press `Backspace` or click `[< Back]` to go back.\n";

static void open_link(const char *url)
{
    Source *now = page[npage - 1].src;
    if (*url == '#') {
        bool note = now->note;
        if (note)                               // 目次から: 元の文書へ戻ってから、見出しへ
            go_back();
        open_page(page[npage - 1].src);         // 同じ文書の中でも、戻れるように
        if (!go_anchor(url + 1))
            go_back();
        return;
    }
    if (strstr(url, "://") || !strncmp(url, "mailto:", 7)) {
        snprintf(message, sizeof(message), "%s", url);
        return;
    }
    size_t len;
    char *path = resolve(now->path, url), *text = read_file(path, &len);
    if (!text && errno == EISDIR) {
        char *dir = path;
        path = malloc(strlen(dir) + 12);
        sprintf(path, "%s%sREADME.md", dir, *dir && dir[strlen(dir) - 1] == '/' ? "" : "/");
        free(dir);
        text = read_file(path, &len);
    }
    const char *dot = strrchr(path, '.'), *hash = strchr(url, '#');
    if (!text) {
        snprintf(message, sizeof(message), "%s: %s", path, strerror(errno));
        free(path);
        return;
    }
    static const char *const pictures[] = {".png", ".jpg", ".jpeg", ".gif", ".bmp"};
    for (int i = 0; i < 5; i++) {
        if (dot && !strcasecmp(dot, pictures[i])) {     // 画像だけのページにする
            free(text);
            const char *name = strrchr(path, '/');
            text = malloc(strlen(path) + 16);
            len = sprintf(text, "![](<%s>)\n", name ? name + 1 : path);
            dot = nullptr;
        }
    }
    if (dot && strcasecmp(dot, ".md") && strcasecmp(dot, ".markdown")) {        // ほかのファイルは、そのまま見せる
        char *code = malloc(len + 64);           // 前後の囲みは 19 + 17 文字
        int n = sprintf(code, "``````````````text\n");
        memcpy(code + n, text, len);
        len = n + len + sprintf(code + n + len, "\n``````````````\n");
        free(text);
        text = code;
    }
    Source *s = malloc(sizeof(Source));
    *s = (Source){path, text, len, nullptr};
    open_page(s);
    if (hash)
        go_anchor(hash + 1);
}

// ---- 探す ----

// 行 y の i 文字目から pattern が始まれば、終わりの場所を返す。折り返した行の続きも見る
static bool match_at(int y, int i, int *ey, int *ei)
{
    if (!*pattern)
        return false;
    bool any_case = true;               // 大文字を書いたときだけ、区別する
    for (const uint32_t *p = pattern; *p; p++)
        any_case &= !iswupper(*p);
    for (const uint32_t *p = pattern; *p; p++) {
        while (i >= doc->line[y].n) {
            if (!doc->line[y].more || y + 1 >= doc->nline)
                return false;
            i = doc->line[++y].prefix;
            if (*p == ' ')              // 折り返したところの空白は、行に残っていない
                p++;
            if (!*p)
                break;
        }
        if (!*p)
            break;
        uint32_t c = doc->line[y].ch[i].c;
        if ((any_case ? towlower(c) : c) != *p)
            return false;
        i++;
    }
    *ey = y;
    *ei = i;
    return true;
}

static bool line_matches(int y)
{
    int ey, ei;
    for (int i = doc->line[y].prefix; i < doc->line[y].n; i++)
        if (match_at(y, i, &ey, &ei))
            return true;
    return false;
}

static void search(bool back)
{
    if (!*pattern) {
        strcpy(message, "No previous search");
        return;
    }
    for (int y = top + (back ? -1 : 1); y >= 0 && y < doc->nline; y += back ? -1 : 1) {
        if (line_matches(y)) {
            char s[sizeof(pattern) / sizeof(*pattern) * 4 + 1], *w = s;
            for (const uint32_t *p = pattern; *p; p++)
                w += utf8_put(w, *p);
            *w = '\0';
            snprintf(message, sizeof(message), "%c%.140s   n:next  N:previous", backward ? '?' : '/', s);
            top = y;
            return;
        }
    }
    strcpy(message, "Pattern not found");
}

// 行 y の、見つかった文字と選んだ文字の印。なければ NULL
static bool *marks(int y)
{
    static bool *mark;
    static int cap;
    const Line *l = &doc->line[y];
    bool any = false;
    int first, end;
    bool chosen = picked && range_on(doc, pick, y, &first, &end);
    if ((!*pattern && !chosen) || !l->n)
        return nullptr;
    if (l->n > cap)
        mark = realloc(mark, (cap = l->n * 2));
    memset(mark, 0, l->n);
    int from = y;
    while (from > 0 && y - from < 4 && doc->line[from - 1].more)
        from--;
    for (int k = from; k <= y; k++) {
        for (int i = doc->line[k].prefix, ey, ei; i < doc->line[k].n; i++) {
            if (!match_at(k, i, &ey, &ei) || ey < y)
                continue;
            int a = k == y ? i : l->prefix, b = ey == y ? ei : l->n;
            for (; a < b; a++)
                mark[a] = any = true;
        }
    }
    for (; chosen && first < end; first++)
        mark[first] = any = true;
    return any ? mark : nullptr;
}

// ---- スクロールバー（端末のエディタ mi と同じ形・同じ動き） ----

static int bar_size(void)           // つまみの長さ
{
    int h = height(), n = doc->nline > h ? h * h / doc->nline : h;
    return n < 1 ? 1 : n;
}

static int bar_pos(void)            // つまみの上端
{
    return max_top() ? (long)top * (height() - bar_size()) / max_top() : 0;
}

static int top_for(int pos)         // つまみの上端を pos に置く top（bar_pos の逆。切り上げなので、マウスからずれない）
{
    int range = height() - bar_size();
    pos = pos < 0 ? 0 : pos > range ? range : pos;
    return range > 0 ? ((long)pos * max_top() + range - 1) / range : 0;
}

enum { MOUSE = 512 };                // read_key の答え
static struct { int button, x, y; bool press; } mouse;      // 届いたもの（x・y は 0 から）
static int grab = -1;               // つまみをつかんだ場所（上端から）。つかんでいなければ -1
static int hold, hold_y;            // つまみの外を押し続けている向き（-1・1）と、その行
static long long hold_at;           // 次に 1 ページ送る時刻

static long long now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000LL + t.tv_nsec / 1000000;
}

static int link_at(int x, int y)    // 画面の x 桁 y 行にあるリンク。なければ -1
{
    if (y < 0 || y >= height() || top + y >= doc->nline)
        return -1;
    const Line *l = &doc->line[top + y];
    x -= term.margin;
    for (int i = 0; x >= 0 && i < l->n; i++)
        if ((x -= l->ch[i].w) < 0)
            return l->ch[i].link;
    return -1;
}

static void follow(int link)
{
    char *url = strdup(doc->link[link]);        // 開くと、今の文書は捨てられる
    open_link(url);
    free(url);
}

// ---- なぞってコピー ----

static Spot press;                  // 押し始めた文字
static int press_x, press_y;        // その場所（画面の桁と行）
static bool left_top;               // いちばん上の行から離れた。その後で戻ったら、上へ送る

static Spot spot_at(int x, int y)   // 画面の x 桁 y 行の文字
{
    y = top + (y < 0 ? 0 : y >= height() ? height() - 1 : y);
    if (y >= doc->nline)
        return (Spot){doc->nline - 1, doc->nline ? doc->line[doc->nline - 1].n : 0};
    const Line *l = &doc->line[y];
    int i = 0;
    if ((x -= term.margin) < 0)
        return (Spot){y, -1};
    while (i < l->n && (x -= l->ch[i].w) >= 0)
        i++;
    return (Spot){y, i};
}

static void copy_pick(void)
{
    size_t len;
    char *s = range_text(doc, pick, &len);
    int n = 0;
    for (size_t i = 0; i < len; i++)
        n += (s[i] & 0xC0) != 0x80;
    if (n) {
        tty_copy(s, len);
        snprintf(message, sizeof(message), "Copied %d character%s", n, n == 1 ? "" : "s");
    }
    picked = n;
    free(s);
}

static void begin_pick(void)
{
    static long long last;          // 前に押した時刻。続けて同じ所を押すと、コードのかたまりの全部
    static int last_top;
    bool twice = now_ms() - last < 500 && last_top == top && mouse.x == press_x && mouse.y == press_y;
    picked = false;
    edge = 0;
    press = spot_at(mouse.x, mouse.y);
    press_x = mouse.x, press_y = mouse.y;
    last = twice ? 0 : now_ms();
    last_top = top;
    left_top = mouse.y > 0;
    picking = doc->nline > 0;
    if (twice && top + mouse.y < doc->nline && code_range(doc, top + mouse.y, &pick)) {
        picking = false;
        copy_pick();
    }
}

static void move_pick(void)
{
    int was = edge;
    left_top |= mouse.y > 0;
    edge = mouse.y >= height() ? 1 : !mouse.y && left_top ? -1 : 0;
    hold_at = edge && !was ? now_ms() : hold_at;
    pick = range_of(press, spot_at(mouse.x, mouse.y));
    picked = true;
}

static void use_mouse(int page_rows)
{
    static int pressed = -1;                                // 押したリンク。同じリンクの上で離したら開く
    if (mouse.button & 64) {                                // ホイール
        if ((mouse.button & 3) < 2)
            top += mouse.button & 1 ? 3 : -3;
    } else if (!mouse.press) {
        int link = pressed;
        grab = pressed = -1;
        hold = edge = 0;
        bool still = !picked || (mouse.y == press_y && abs(mouse.x - press_x) < 2);     // 1 桁のずれは、手のぶれ
        if (link >= 0 && link == link_at(mouse.x, mouse.y) && still) {
            picked = picking = false;
            follow(link);
        } else if (picking && picked) {
            copy_pick();
        }
        picking = false;
    } else if (mouse.button & 32) {                         // 押したまま動かした
        if (grab >= 0)
            top = top_for(mouse.y - grab);
        else if (picking)
            move_pick();
        hold_y = mouse.y;
    } else if (!(mouse.button & 3) && mouse.x == term.cols - 1 && mouse.y < height()) {
        int pos = bar_pos();
        if (mouse.y >= pos && mouse.y < pos + bar_size()) {
            grab = mouse.y - pos;
            return;
        }
        hold = mouse.y < pos ? -1 : 1;
        hold_y = mouse.y;
        hold_at = now_ms() + 400;
        top += hold * page_rows;
    } else if (!(mouse.button & 3)) {
        pressed = link_at(mouse.x, mouse.y);
        if (mouse.y < height())
            begin_pick();
        sel = pressed >= 0 ? pressed : sel;
    }
}

static void keep_holding(int page_rows)                     // つまみがマウスの位置に来るまで、1 ページずつ
{
    int was = top;
    if (now_ms() < hold_at)
        return;
    if (edge) {                                             // なぞったまま、画面の端にいる
        top += edge;
        top = top < 0 ? 0 : top > max_top() ? max_top() : top;
        pick = range_of(press, spot_at(mouse.x, mouse.y));
        edge = top == was ? 0 : edge;
        hold_at = now_ms() + 40;
        return;
    }
    if (hold > 0 ? hold_y >= bar_pos() + bar_size() : hold_y < bar_pos())
        top += hold * page_rows;
    top = top < 0 ? 0 : top > max_top() ? max_top() : top;
    hold = top == was ? 0 : hold;
    hold_at = now_ms() + 50;
}

// ---- 描く ----

static int shown_top, shown_sel;
static bool shown_picked;
static Range shown_pick;
static bool all = true;             // 次は全部を描き直す

static void draw_rows(int from, int to)     // 画面の from 行目から to 行目の手前まで
{
    for (int y = from; y < to; y++) {
        outf("\033[%d;1H\033[0m\033[K%*s", y + 1, term.margin, "");
        if (top + y < doc->nline)
            put_chars(doc, &doc->line[top + y], marks(top + y), sel, true);
    }
    for (int y = from; y < to && top + y < doc->nline; y++) {
        const Line *l = &doc->line[top + y];
        int n = 1;
        if (l->image < 0)
            continue;
        while (y + n < to && top + y + n < doc->nline && l[n].image == l->image)
            n++;
        image_draw(doc->image[l->image], term.margin + l->at, y, l->row, n);
        y += n - 1;
    }
}

static void draw_bar(void)
{
    int pos = bar_pos(), end = pos + bar_size();
    for (int y = 0; y < height(); y++)
        outf("\033[%d;%dH%s%c%s", y + 1, term.cols, y == pos ? "\033[7m" : "", y >= pos && y < end ? ' ' : '|', y == end - 1 ? "\033[0m" : "");
}

// いちばん下の行。戻るボタンと、右のキーの案内は、押せる
static const char back_button[] = " [< Back]", hints[] = "/:search  t:contents  h:help  q:quit ";
static int hints_at = -1;           // 案内の左端の桁。入らなくて出していなければ -1

static int button_at(int x, int y)  // 画面の x 桁 y 行にあるボタンのキー。なければ 0
{
    if (y != term.rows - 1 || x < 0)
        return 0;
    if (npage > 1 && x >= 1 && x < (int)strlen(back_button))
        return 127;
    x -= hints_at;
    if (hints_at < 0 || x < 0 || x >= (int)strlen(hints) || hints[x] == ' ')
        return 0;
    while (x > 0 && hints[x - 1] != ' ')
        x--;
    return hints[x];
}

static int use_button(void)         // 押して、同じボタンの上で離したら、そのキー
{
    static int pressed;
    int key = button_at(mouse.x, mouse.y), was = pressed;
    if (mouse.button & (64 | 32))
        return MOUSE;
    pressed = mouse.press && !(mouse.button & 3) ? key : 0;
    return !mouse.press && key && key == was ? key : MOUSE;
}

static void draw_status(void)
{
    char left[256 + sizeof(back_button)], *info = left;
    Source *s = page[npage - 1].src;
    int last = top + height() < doc->nline ? top + height() : doc->nline;
    const char *url = sel >= 0 ? doc->link[sel] : nullptr;
    if (npage > 1)
        info += sprintf(info, "%s ", back_button);
    if (*message)
        snprintf(info, 256, " %s", message);
    else if (url)
        snprintf(info, 256, " Enter: %s", url);
    else {
        // 窓が狭くてキーの案内が入らないときは、フォルダを省く
        const char *name = s->path ? s->path : s->note ? "" : "(stdin)", *slash = strrchr(name, '/');
        if (slash && (int)(info - left + strlen(name) + strlen(hints)) + 9 > term.cols)
            name = slash + 1;
        snprintf(info, 256, " %s%s%s  %d%%", s->note ? s->note : "", s->note && s->path ? ": " : "", name,
                 doc->nline ? last * 100 / doc->nline : 100);
    }
    *message = '\0';
    int n;
    Ch *c = decode(left, strlen(left), 0, &n);
    int room = term.cols - 1, w = 0, i = 0;
    outf("\033[%d;1H\033[0;7m", term.rows);
    for (; i < n && w + c[i].w <= room; i++) {
        out_char(c[i].c);
        w += c[i].w;
    }
    free(c);
    hints_at = room - (int)strlen(hints);
    if (w + 2 <= hints_at) {
        outf("%*s%s", hints_at - w, "", hints);
        w = room;
    } else {
        hints_at = -1;
    }
    outf("%*s\033[0m\033[K", room - w, "");
}

static int link_line(int link, int from, int step)      // link のある行を from から探す
{
    for (int y = from; y >= 0 && y < doc->nline; y += step)
        for (int i = 0; i < doc->line[y].n; i++)
            if (doc->line[y].ch[i].link == link)
                return y;
    return -1;
}

static void draw(void)
{
    top = top > max_top() ? max_top() : top;
    top = top < 0 ? 0 : top;
    int d = top - shown_top, h = height();
    bool bar = all || d || sel != shown_sel;
    outs("\033[?2026h");                                // 終わるまで画面を変えない（知らない端末は無視する）
    if (all || abs(d) > h * 2 / 3) {
        draw_rows(0, h);
    } else {
        if (d) {                                        // 端末に送ってもらい、出てきた行だけを描く
            outf("\033[1;%dr\033[%d%c\033[r", h, abs(d), d > 0 ? 'S' : 'T');
            d > 0 ? draw_rows(h - d, h) : draw_rows(0, -d);
        }
        for (int y = 0; sel != shown_sel && y < h && top + y < doc->nline; y++) {
            const Line *l = &doc->line[top + y];
            for (int i = 0; i < l->n; i++) {
                if (l->ch[i].link >= 0 && (l->ch[i].link == sel || l->ch[i].link == shown_sel)) {
                    draw_rows(y, y + 1);
                    break;
                }
            }
        }
        for (int y = 0; (picked || shown_picked) && y < h && top + y < doc->nline; y++) {       // 選んだ範囲が変わった行
            int a = 0, b = 0, c = 0, e = 0;
            bool now = picked && range_on(doc, pick, top + y, &a, &b), old = shown_picked && range_on(doc, shown_pick, top + y, &c, &e);
            if (now != old || (now && (a != c || b != e))) {
                draw_rows(y, y + 1);
                bar = true;                             // 行を消すと、バーも消える
            }
        }
    }
    shown_picked = picked;
    shown_pick = pick;
    if (bar)
        draw_bar();
    draw_status();
    outs("\033[?2026l");
    out_flush();
    shown_top = top;
    shown_sel = sel;
    all = false;
}

static void select_link(int step)
{
    int from = top, to = top + height() < doc->nline ? top + height() : doc->nline;
    int at = sel >= 0 ? link_line(sel, 0, 1) : -1;
    if (at >= from && at < to) {
        sel += step;                    // 番号は、文書に出てくる順
    } else {                            // 見えている中の、初め（終わり）のリンク
        sel = -1;
        for (int y = step > 0 ? from : to - 1; y >= from && y < to && sel < 0; y += step)
            for (int i = 0; i < doc->line[y].n; i++)
                if (doc->line[y].ch[i].link >= 0 && (sel < 0 || step < 0))
                    sel = doc->line[y].ch[i].link;
        if (sel >= 0)
            return;
        for (int y = step > 0 ? to : from - 1; y >= 0 && y < doc->nline && sel < 0; y += step)
            for (int i = 0; i < doc->line[y].n; i++)
                if (doc->line[y].ch[i].link >= 0 && (sel < 0 || step < 0))
                    sel = doc->line[y].ch[i].link;
    }
    while (sel >= 0 && sel < doc->nlink && (at = link_line(sel, 0, 1)) < 0)     // 文字のないリンクは飛ばす
        sel += step;
    if (sel < 0 || sel >= doc->nlink) {
        sel = sel < 0 ? -1 : doc->nlink - 1;
        while (sel >= 0 && link_line(sel, 0, 1) < 0)
            sel--;
        strcpy(message, "No more links");
        return;
    }
    if (at < top || at >= top + height())
        top = at - height() / 3;
}

// ---- キー ----

enum { UP = 256, DOWN, LEFT, RIGHT, PAGE_UP, PAGE_DOWN, HOME, END, BACKTAB, RESIZE, TICK, NOTHING };

static bool pending;                    // 検索の文字を打っている間に、画面の大きさが変わった

enum { ESC_WAIT = 200 };                // Esc の後、矢印などの続きを待つ時間（ms）。遅い回線でも、Esc と取り違えないように

static int escape(void)                 // Esc: 選択を消す、前の文書へ戻る、どちらもなければ終わる
{
    bool note = page[npage - 1].src->note;      // 目次では、リンクがいつも選ばれている
    if (picked || (sel >= 0 && !note)) {
        picked = false;
        sel = -1;
        return NOTHING;
    }
    return go_back() ? NOTHING : 'q';
}

static int read_key(void)
{
    static bool again;                  // Esc が続けて届いた。2 つ目の分
    bool timer = hold || edge;
    long long wait = timer ? hold_at - now_ms() : -1;
    int c = again ? 27 : pending ? KEY_RESIZED : tty_key(timer && wait < 0 ? 0 : wait);
    again = false;
    if (c == KEY_RESIZED)
        return RESIZE;
    if (c == KEY_NONE)
        return TICK;
    if (c != 27)
        return c < 0 ? 'q' : c;                         // 端末がなくなったら終わる
    if ((c = tty_key(ESC_WAIT)) != '[' && c != 'O') {
        again = c == 27;
        return c == KEY_NONE || again ? 27 : NOTHING;
    }
    int n = 0, v[3] = {0};
    if ((c = tty_key(50)) == '<') {                    // マウス（?1006 の形）: 番号 ; 桁 ; 行、押したら M・離したら m
        while ((c = tty_key(50)) >= 0 && (c == ';' || (c >= '0' && c <= '9')))
            if (c == ';')
                n += n < 2;
            else
                v[n] = v[n] < 10000 ? v[n] * 10 + c - '0' : v[n];
        mouse.button = v[0], mouse.x = v[1] - 1, mouse.y = v[2] - 1, mouse.press = c == 'M';
        return c == 'M' || c == 'm' ? MOUSE : NOTHING;
    }
    for (; c >= 0 && (c == ';' || (c >= '0' && c <= '9')); c = tty_key(50))
        n = c == ';' ? n * 100 : n * 10 + c - '0';
    switch (c) {
    case 'A': return UP;
    case 'B': return DOWN;
    case 'C': return RIGHT;
    case 'D': return LEFT;
    case 'H': return HOME;
    case 'F': return END;
    case 'Z': return BACKTAB;
    case '~': return n == 5 ? PAGE_UP : n == 6 ? PAGE_DOWN : n == 1 || n == 7 ? HOME : n == 4 || n == 8 ? END : NOTHING;
    }
    return NOTHING;
}

static bool ask_pattern(char mark)      // いちばん下の行で 1 行を読む
{
    char s[256] = "";
    int n = 0;
    for (;;) {
        outf("\033[%d;1H\033[0m\033[K%c%s\033[?25h", term.rows, mark, s);
        out_flush();
        int c = tty_key(-1);
        if (c == KEY_RESIZED) {         // 大きさが変わった。終わってから組み直す
            pending = true;
            term_size();
            continue;
        }
        if (c == '\r' || c == '\n')
            break;
        if (c == 27 && (c = tty_key(ESC_WAIT)) == '[') {     // マウス・矢印などは読み捨てる
            while ((c = tty_key(50)) >= 0 && c < '@')
                ;
            continue;
        }
        if (c < 0 || c == 27 || c == 3 || ((c == 127 || c == 8) && !n)) {
            outs("\033[?25l");
            return false;
        }
        if (c == 127 || c == 8) {
            while (n > 0 && ((unsigned char)s[--n] & 0xC0) == 0x80)
                ;
            s[n] = '\0';
        } else if (c >= ' ' && n < (int)sizeof(s) - 1) {
            s[n++] = c;
            s[n] = '\0';
        }
    }
    outs("\033[?25l");
    if (n) {
        int k;
        Ch *c = decode(s, n, 0, &k);
        k = k < 127 ? k : 127;
        for (int i = 0; i < k; i++)
            pattern[i] = c[i].c;
        pattern[k] = 0;
        free(c);
    }
    all = true;
    return true;
}

static void reload(void)
{
    Source *s = page[npage - 1].src;
    size_t len;
    char *text = s->path && !s->note ? read_file(s->path, &len) : nullptr;
    const char *dot = s->path ? strrchr(s->path, '.') : nullptr;
    if (text && (npage == 1 || (dot && !strcasecmp(dot, ".md")))) {
        free(s->text);
        s->text = text;
        s->len = len;
    } else {
        free(text);
    }
}

void view(char *path, char *text, size_t len)
{
    Source *first = malloc(sizeof(Source));
    *first = (Source){path ? strdup(path) : nullptr, text, len, nullptr};
    tty_watch_size();
    outs("\033[?1049h\033[?25l\033[?1002h\033[?1006h\033[H\033[2J");
    open_page(first);
    for (int k = 0;;) {
        if (k != MOUSE || !tty_ready())                 // 続けて届くマウスの動きは、まとめて描く
            draw();
        k = read_key();
        int page_rows = height() > 2 ? height() - 1 : 1;
        Source *was = page[npage - 1].src;
        int pages = npage;
        k = k == MOUSE ? use_button() : k == 27 ? escape() : k;
        switch (k) {
        case 'q': case 'Q': case 3:
            outs("\033[r\033[?1006l\033[?1002l\033[?25h\033[?1049l");
            out_flush();
            tty_raw(false);
            while (npage)
                drop_page();
            doc_free(doc);
            return;
        case ' ': case 'f': case 6: case PAGE_DOWN: top += page_rows; break;
        case 'b': case 2: case PAGE_UP: top -= page_rows; break;
        case 'd': case 4: top += height() / 2; break;
        case 'u': case 21: top -= height() / 2; break;
        case 'j': case 'e': case 14: case DOWN: top++; break;
        case 'k': case 'y': case 16: case UP: top--; break;
        case 'g': case '<': case HOME: top = 0; break;
        case 'G': case '>': case END: top = max_top(); break;
        case '\t': select_link(1); break;
        case BACKTAB: select_link(-1); break;
        case '\r': case '\n': case RIGHT:
            if (sel >= 0) {
                follow(sel);
            } else if (k != RIGHT) {
                top++;
            }
            break;
        case 127: case 8: case LEFT:
            if (!go_back())
                strcpy(message, "This is the first page");
            break;
        case 't': open_contents(); break;
        case 'h': case 'H': open_note("help", strdup(help)); break;
        case '/': case '?':
            if (ask_pattern(k)) {
                backward = k == '?';
                search(backward);
            }
            break;
        case 'n': search(backward); break;
        case 'N': search(!backward); break;
        case MOUSE: use_mouse(page_rows); break;
        case TICK: keep_holding(page_rows); break;
        case 'r': case 12: case RESIZE: {
            int pos = top < doc->nline ? doc->line[top].pos : 0, old = term.width, cols = term.cols, rows = term.rows;
            pending = false;
            term_size();
            if (k == 'r')
                reload();
            if (k == 'r' || cols != term.cols || rows != term.rows)     // Ctrl-L だけなら、選んだ文字も残す
                layout();
            top = old == term.width && cols == term.cols ? top : line_at(pos);
            sel = sel < doc->nlink ? sel : -1;
            outs("\033[0m\033[2J");
            all = true;
            break;
        }
        }
        all |= page[npage - 1].src != was || npage != pages;
    }
}
