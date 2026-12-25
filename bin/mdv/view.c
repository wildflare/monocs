// 画面: 行を出す、キーで動かす、リンクをたどる、探す。画面は curses を使わず、直接書く（画像の Sixel と一緒に送るため）
#include "mdv.h"
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/select.h>
#include <termios.h>
#include <unistd.h>
#include <wchar.h>
#include <wctype.h>

Term term = {.cols = 80, .rows = 25, .cell_w = 10, .cell_h = 20};
static int asked_width;             // -w
static int key_fd = -1;
static struct termios saved;
static volatile sig_atomic_t resized;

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
    char s[MB_LEN_MAX];
    size_t n = wcrtomb(s, c, &(mbstate_t){0});
    if (n != (size_t)-1)
        out(s, n);
}

void out_flush(void)
{
    for (size_t at = 0; at < olen;) {
        ssize_t n = write(1, obuf + at, olen - at);
        if (n < 0 && errno != EINTR)
            break;
        at += n > 0 ? n : 0;
    }
    olen = 0;
}

// ---- 端末 ----

static int key_byte(int ms)         // 来なければ -1、画面の大きさが変わったら -2
{
    unsigned char c;
    // SIGWINCH は、待っている間だけ受け取る（on_resize を入れるときに止めてある。描いている間に届いても、ここで気づく）
    sigset_t none;
    sigemptyset(&none);
    for (;;) {
        fd_set r;
        FD_ZERO(&r);
        FD_SET(key_fd, &r);
        int n = pselect(key_fd + 1, &r, nullptr, nullptr, ms < 0 ? nullptr : &(struct timespec){ms / 1000, ms % 1000 * 1000000L}, &none);
        if (resized)
            return -2;
        if (n > 0)
            return read(key_fd, &c, 1) == 1 ? c : -1;
        if (n == 0 || errno != EINTR)
            return -1;
    }
}

void term_size(void)
{
    struct winsize ws = {0};
    if (!ioctl(1, TIOCGWINSZ, &ws) && ws.ws_col >= 20 && ws.ws_row >= 4)
        term.cols = ws.ws_col, term.rows = ws.ws_row;
    term.full = term.cols - 2 * term.margin;
    term.width = asked_width ? asked_width : term.full < 100 ? term.full : 100;
    if (!term.margin && asked_width)            // 続けて出すときは、表も頼まれた幅に
        term.full = asked_width;
    term.width = term.margin && term.width > term.full ? term.full : term.width;
}

static void raw_mode(bool on)
{
    struct termios t = saved;
    if (on) {
        t.c_lflag &= ~(ICANON | ECHO | ISIG);
        t.c_iflag &= ~(IXON | ICRNL);
        t.c_cc[VMIN] = 1;
        t.c_cc[VTIME] = 0;
    }
    tcsetattr(key_fd, on ? TCSANOW : TCSADRAIN, &t);
}

// Sixel を出せるか（DA1 の答えの 4）と、1 文字の大きさ、2 倍の文字の行を出せるか。
// 2 倍の行では、右の端へ動かしたカーソルが半分の桁で止まる（知らない端末は、画面の端まで行く）
static void ask_graphics(void)
{
    char s[128];
    int n = 0, c, h, w;
    term.gfx = G_BLOCKS;
    outs("\r\033#6\033[999C\033[6n\r\033#5\033[16t\033[c");
    out_flush();
    while ((c = key_byte(1000)) != -1 && n < (int)sizeof(s) - 1 && c != 'c')
        if (c >= 0)
            s[n++] = c;
    s[n] = '\0';
    for (char *p = s; (p = strstr(p, "\033[")); p++) {
        int end = 0, row, col;
        if (sscanf(p, "\033[%d;%dR%n", &row, &col, &end) == 2 && end)
            term.big = col > 1 && col <= (term.cols + 1) / 2;
    }
    char *da = strstr(s, "[?"), *size = strstr(s, "[6;");
    for (char *p = da; p; p = strpbrk(p + 2, ";"))
        if (p != da && atoi(p + 1) == 4)
            term.gfx = G_SIXEL;
    if (size && sscanf(size, "[6;%d;%dt", &h, &w) == 2 && h >= 6 && h <= 100 && w >= 3 && w <= 60)
        term.cell_h = h, term.cell_w = w;
}

static void on_resize(int) { resized = 1; }

bool term_init(bool screen)
{
    asked_width = term.width > 0 ? term.width : 0;
    term.margin = screen && isatty(1);
    term_size();
    const char *e = getenv("MDV_GRAPHICS"), *b = getenv("MDV_BIG");
    bool tty = isatty(1);
    if (tty) {
        key_fd = isatty(0) ? 0 : open("/dev/tty", O_RDONLY);
        if (key_fd >= 0 && !tcgetattr(key_fd, &saved)) {
            raw_mode(true);
            if (!e || !b)
                ask_graphics();
            if (!screen)
                raw_mode(false);
        } else {
            key_fd = -1;
        }
    }
    if (b)
        term.big = tty && !strcmp(b, "yes");
    if (e)
        term.gfx = !strcmp(e, "sixel") ? G_SIXEL : !strcmp(e, "blocks") ? G_BLOCKS : G_NONE;
    return tty && (key_fd >= 0 || !screen);
}

// ---- 1 行を出す ----

static void put_attr(int attr)
{
    // 色は 256 色の番号。明るい地でも暗い地でも読めるもの。コードは地の色も決める
    static const char *const color[COLOR_MASK + 1] = {
        [C_H1] = ";38;5;33", [C_H2] = ";38;5;37", [C_H3] = ";38;5;71", [C_LINK] = ";38;5;32",
        [C_CODE] = ";38;5;223;48;5;238", [C_BLOCK] = ";38;5;252;48;5;236", [C_DIM] = ";38;5;244", [C_QUOTE] = ";38;5;71",
        [C_MARK] = ";38;5;172"};
    const char *c = color[attr & COLOR_MASK];
    outf("\033[0%s%s%s%s%s%sm", attr & BOLD ? ";1" : "", attr & ITALIC ? ";3" : "", attr & UNDER ? ";4" : "",
         attr & REVERSE ? ";7" : "", attr & STRIKE ? ";9" : "", c ? c : "");
}

static bool web(const char *s) { return !strncmp(s, "http://", 7) || !strncmp(s, "https://", 8); }

// mark[i] が真の文字と、リンク sel は反転する。画面では、入りきらない分（狭い窓の表）を切る
static void put_chars(const Doc *d, const Line *l, const bool *mark, int sel, bool color)
{
    int attr = 0, link = -1, room = term.margin ? (l->big ? term.cols / 2 : term.cols) - term.margin : INT_MAX;
    for (int i = 0; i < l->n && (room -= l->ch[i].w) >= 0; i++) {
        Ch c = l->ch[i];
        if (color) {
            int a = c.attr ^ ((mark && mark[i]) || (sel >= 0 && c.link == sel) ? REVERSE : 0);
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
    if (attr)
        outs("\033[0m");
}

static void put_size(const Line *l)     // カーソルのある行の、文字の大きさ
{
    if (term.big)
        outs(l && l->big ? l->big == 1 ? "\033#3" : "\033#4" : "\033#5");
}

void print_doc(Doc *d, bool color)
{
    for (int i = 0; i < d->nline; i++) {
        Line l = d->line[i];
        while (!color && l.n && l.ch[l.n - 1].c == ' ')
            l.n--;
        if (l.image < 0) {
            put_size(&l);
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
        image_draw(d->image[l.image], width_of(l.ch, l.prefix), -1, 0, rows);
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
static char message[200];
static wchar_t pattern[128];
static bool backward;

static int height(void) { return term.rows - 1; }
static int max_top(void) { return doc->nline > height() ? doc->nline - height() : 0; }

static void layout(void)            // 今の文書を、今の幅で組み直す
{
    Source *s = page[npage - 1].src;
    if (doc)
        doc_free(doc);
    doc = render(s->text, s->len, s->path);
}

static int line_at(int pos)         // pos 文字目のある行
{
    int i = 0;
    while (i + 1 < doc->nline && doc->line[i + 1].pos <= pos)
        i++;
    return i - (i && doc->line[i].big == 2);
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
    char *text = nullptr;
    size_t n;
    FILE *f = open_memstream(&text, &n);
    int now = 0, line = top, low = 6;
    fputs("# Contents\n\n", f);
    for (int i = 0; i < doc->nheading; i++)
        low = doc->heading[i].level < low ? doc->heading[i].level : low;
    for (int i = 0; i < doc->nheading; i++) {
        Heading *h = &doc->heading[i];
        now = doc->anchor[h->anchor].line <= line ? i : now;
        fprintf(f, "%*s- [", (h->level - low) * 2, "");
        for (const char *p = h->title; *p; p++) {
            if (strchr("\\`*_{}[]()<>#+-.!|~&", *p))
                fputc('\\', f);
            fputc(*p, f);
        }
        fprintf(f, "](<#%s>)\n", doc->anchor[h->anchor].name);
    }
    fclose(f);
    open_note("contents", text);
    sel = now < doc->nlink ? now : -1;          // 今いる見出しを選んでおく
}

static const char help[] =
    "# mdv\n\n"
    "| Key | Action |\n|---|---|\n"
    "| `Space` `f` `PgDn` | Next page |\n| `b` `PgUp` | Previous page |\n| `d` `u` | Half a page down, up |\n"
    "| `j` `k` `↓` `↑` | One line down, up |\n| `g` `G` `Home` `End` | Top, bottom |\n"
    "| `Tab` `Shift-Tab` | Select the next, previous link |\n| `Enter` | Open the selected link |\n"
    "| `Backspace` `←` | Go back |\n| `t` | Table of contents |\n"
    "| `/` `?` `n` `N` | Search forward, backward, next, previous |\n| `r` `Ctrl-L` | Reload the file, redraw |\n| `q` | Quit |\n\n"
    "Press `Backspace` to go back.\n";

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
        char *code = malloc(len + 32);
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

static int step_of(int y) { return doc->line[y].big ? 2 : 1; }      // 折り返しの続きは、2 倍の文字なら 2 行先

// 行 y の i 文字目から pattern が始まれば、終わりの場所を返す。折り返した行の続きも見る
static bool match_at(int y, int i, int *ey, int *ei)
{
    if (!*pattern)
        return false;
    bool any_case = true;               // 大文字を書いたときだけ、区別する
    for (const wchar_t *p = pattern; *p; p++)
        any_case &= !iswupper(*p);
    for (const wchar_t *p = pattern; *p; p++) {
        while (i >= doc->line[y].n) {
            if (!doc->line[y].more || y + step_of(y) >= doc->nline)
                return false;
            y += step_of(y);
            i = doc->line[y].prefix;
            if (*p == ' ')              // 折り返したところの空白は、行に残っていない
                p++;
            if (!*p)
                break;
        }
        if (!*p)
            break;
        wint_t c = doc->line[y].ch[i].c;
        if ((any_case ? towlower(c) : c) != (wint_t)*p)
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
    for (int i = doc->line[y].prefix; i < doc->line[y].n && doc->line[y].big != 2; i++)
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
            top = y;
            return;
        }
    }
    strcpy(message, "Pattern not found");
}

// 行 y の、見つかった文字の印。なければ NULL
static bool *marks(int y)
{
    static bool *mark;
    static int cap;
    const Line *l = &doc->line[y];
    bool any = false;
    if (!*pattern || !l->n)
        return nullptr;
    if (l->n > cap)
        mark = realloc(mark, (cap = l->n * 2));
    memset(mark, 0, l->n);
    int from = y, step = step_of(y);
    while (from >= step && y - from < 4 * step && doc->line[from - step].more)
        from -= step;
    for (int k = from; k <= y; k += step) {
        for (int i = doc->line[k].prefix, ey, ei; i < doc->line[k].n; i++) {
            if (!match_at(k, i, &ey, &ei) || ey < y)
                continue;
            int a = k == y ? i : l->prefix, b = ey == y ? ei : l->n;
            for (; a < b; a++)
                mark[a] = any = true;
        }
    }
    return any ? mark : nullptr;
}

// ---- 描く ----

static int shown_top, shown_sel;
static bool all = true;             // 次は全部を描き直す

static void draw_rows(int from, int to)     // 画面の from 行目から to 行目の手前まで
{
    for (int y = from; y < to; y++) {
        const Line *l = top + y < doc->nline ? &doc->line[top + y] : nullptr;
        outf("\033[%d;1H", y + 1);
        put_size(l);
        outf("\033[0m\033[K%*s", term.margin, "");
        if (l)
            put_chars(doc, &doc->line[top + y], marks(top + y), sel, true);
    }
    for (int y = from; y < to && top + y < doc->nline; y++) {
        const Line *l = &doc->line[top + y];
        int n = 1;
        if (l->image < 0)
            continue;
        while (y + n < to && top + y + n < doc->nline && l[n].image == l->image)
            n++;
        image_draw(doc->image[l->image], term.margin + width_of(l->ch, l->prefix), y, l->row, n);
        y += n - 1;
    }
}

static void draw_status(void)
{
    char left[256];
    Source *s = page[npage - 1].src;
    int last = top + height() < doc->nline ? top + height() : doc->nline;
    const char *url = sel >= 0 ? doc->link[sel] : nullptr;
    if (*message)
        snprintf(left, sizeof(left), " %s", message);
    else if (url)
        snprintf(left, sizeof(left), " Enter: %s", url);
    else
        snprintf(left, sizeof(left), " %s%s%s  %d%%", s->note ? s->note : "", s->note && s->path ? ": " : "",
                 s->path ? s->path : s->note ? "" : "(stdin)", doc->nline ? last * 100 / doc->nline : 100);
    *message = '\0';
    const char *right = "Tab:link  t:contents  h:help  q:quit ";
    int n;
    Ch *c = decode(left, strlen(left), 0, &n);
    int room = term.cols - 1, w = 0, i = 0;
    outf("\033[%d;1H", term.rows);
    put_size(nullptr);
    outs("\033[0;7m");
    for (; i < n && w + c[i].w <= room; i++) {
        out_char(c[i].c);
        w += c[i].w;
    }
    free(c);
    if (w + 2 + (int)strlen(right) <= room) {
        outf("%*s%s", room - w - (int)strlen(right), "", right);
        w = room;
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
    }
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

enum { UP = 256, DOWN, LEFT, RIGHT, PAGE_UP, PAGE_DOWN, HOME, END, BACKTAB, RESIZE, NOTHING };

static bool pending;                    // 検索の文字を打っている間に、画面の大きさが変わった

static int read_key(void)
{
    int c = pending ? -2 : key_byte(-1);
    if (c == -2)
        return RESIZE;
    if (c != 27)
        return c < 0 ? 'q' : c;                         // 端末がなくなったら終わる
    if ((c = key_byte(50)) != '[' && c != 'O')
        return NOTHING;
    int n = 0;
    while ((c = key_byte(50)) >= 0 && (c == ';' || (c >= '0' && c <= '9')))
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
        int c = key_byte(-1);
        if (c == -2) {                  // 大きさが変わった。終わってから組み直す
            resized = 0;
            pending = true;
            term_size();
            continue;
        }
        if (c == '\r' || c == '\n')
            break;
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
    if (n && mbstowcs(pattern, s, 127) == (size_t)-1)
        *pattern = 0;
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
    sigset_t winch;
    sigemptyset(&winch);
    sigaddset(&winch, SIGWINCH);
    sigprocmask(SIG_BLOCK, &winch, nullptr);
    sigaction(SIGWINCH, &(struct sigaction){.sa_handler = on_resize}, nullptr);
    outs("\033[?1049h\033[?25l\033[H\033[2J");
    open_page(first);
    for (;;) {
        draw();
        int k = read_key(), page_rows = height() > 2 ? height() - 1 : 1;
        Source *was = page[npage - 1].src;
        int pages = npage;
        switch (k) {
        case 'q': case 'Q': case 3:
            outs("\033[r\033[?25h\033[?1049l");
            out_flush();
            raw_mode(false);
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
                char *url = strdup(doc->link[sel]);
                open_link(url);
                free(url);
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
        case 27: sel = -1; break;
        case 'r': case 12: case RESIZE: {
            int pos = top < doc->nline ? doc->line[top].pos : 0, old = term.width, cols = term.cols;
            resized = pending = false;
            term_size();
            if (k == 'r')
                reload();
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
