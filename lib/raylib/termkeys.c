// 端末から届いたバイトを、キー・マウスの知らせに直して並びに入れる（termscreen.c の受けるほう）
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "termscreen_int.h"
#include <poll.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

enum {                                      // raylib の KeyboardKey と同じ番号
    K_ESC = 256, K_ENTER, K_TAB, K_BACKSPACE, K_INSERT, K_DELETE, K_RIGHT, K_LEFT, K_DOWN, K_UP,
    K_PAGE_UP, K_PAGE_DOWN, K_HOME, K_END, K_F1 = 290, K_SHIFT = 340
};

static TermEvent queue[256];
static unsigned q_head, q_tail;
static uint8_t in[512];
static int in_len;
static int64_t in_time;                     // 最後に届いた時刻
static volatile sig_atomic_t resized;

static void push(TermEvent e)
{
    if (q_tail - q_head < 256)
        queue[q_tail++ % 256] = e;
}

static void push_key(int key, int ch, int mods)     // mods: 1 Shift、2 Alt、4 Ctrl
{
    push((TermEvent){.type = TERM_KEY, .key = key, .ch = ch, .shift = mods & 1, .alt = mods & 2, .ctrl = mods & 4});
}

// 文字を出すキー（US 配列。日本語配列では記号の場所が違うが、文字 ch はどちらでも正しい）
static int char_key(int c)
{
    static const char low[] = "`1234567890-=[]\\;',./", high[] = "~!@#$%^&*()_+{}|:\"<>?";
    const char *p;
    if (c <= 0 || c >= 128)
        return 0;
    if (c >= 'a' && c <= 'z')
        return c - 'a' + 'A';
    return (p = strchr(high, c)) ? low[p - high] : c == ' ' || (c >= 'A' && c <= 'Z') || strchr(low, c) ? c : 0;
}

static void push_char(int c, int mods)
{
    bool shifted = (c >= 'A' && c <= 'Z') || (c > ' ' && strchr("~!@#$%^&*()_+{}|:\"<>?", c));
    push_key(char_key(c), mods & 6 ? 0 : c, mods | shifted);
}

static void push_mouse(int b, int x, int y, bool up)
{
    if (!term.src_w)
        return;
    double px = term.pixel_mouse ? x - 1 : (x - 0.5) * term.cell_w, py = term.pixel_mouse ? y - 1 : (y - 0.5) * term.cell_h;
    TermEvent e = {.type = TERM_MOVE};
    e.x = (px - term.pic_x * term.cell_w) * term.src_w * term.tile_w / ((double)term.pic_w * term.cell_w);
    e.y = (py - term.pic_y * term.cell_h) * term.src_h * term.tile_h / ((double)term.pic_h * term.cell_h);
    if (b & 64) {
        push((TermEvent){.type = TERM_WHEEL, .x = (b & 3) == 2 ? 1 : (b & 3) == 3 ? -1 : 0, .y = (b & 3) == 0 ? 1 : (b & 3) == 1 ? -1 : 0});
        return;
    }
    push(e);
    if (!(b & 32) && (b & 3) != 3) {
        e.type = up ? TERM_UP : TERM_DOWN;
        e.key = (b & 3) == 0 ? 0 : (b & 3) == 2 ? 1 : 2;
        push(e);
    }
}

// win32-input-mode（ESC [ ? 9001 h。Windows Terminal と postty）の知らせ ESC [ Vk ; Sc ; Uc ; Kd ; Cs ; Rc _。
// Kd は 1 が押した・0 が放した、Uc は文字、Cs は一緒に押しているキー
static void push_win32(const int *a)
{
    static const short keys[256] = {
        [8] = K_BACKSPACE, [9] = K_TAB, [13] = K_ENTER, [16] = K_SHIFT, K_SHIFT + 1, K_SHIFT + 2, [27] = K_ESC, [32] = ' ',
        K_PAGE_UP, K_PAGE_DOWN, K_END, K_HOME, K_LEFT, K_UP, K_RIGHT, K_DOWN, [45] = K_INSERT, K_DELETE};
    static short held[256];                 // 押したときに知らせた番号（放すときも同じ番号に）
    static bool real_mods;                  // Shift なども、キーとして届く
    static int high;                        // 2 つに分かれて届く文字の前半
    int vk = a[0] & 255, c = a[2], state = a[4];
    if (!a[3]) {
        if (held[vk])
            push((TermEvent){.type = TERM_KEY_UP, .key = held[vk]});
        held[vk] = 0;
        return;
    }
    if (vk == 'C' && (state & 0x0C) && !(state & 0x03)) {
        push((TermEvent){.type = TERM_QUIT});
        return;
    }
    if (c >= 0xD800 && c < 0xDC00) {
        high = c;
        return;
    }
    if (c >= 0xDC00 && c < 0xE000)
        c = 0x10000 + ((high & 0x3FF) << 10) + (c & 0x3FF);
    real_mods |= vk >= 16 && vk <= 18;
    TermEvent e = {.type = TERM_KEY, .key = keys[vk], .ch = c < ' ' || c == 0x7F || (state & 0x0F) == 8 ? 0 : c, .exact = vk != 0};
    if ((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9'))
        e.key = vk;
    else if (vk >= 112 && vk <= 123)
        e.key = K_F1 + vk - 112;
    else if (!e.key && vk)
        e.key = char_key(c);
    if (!real_mods)
        e.shift = state & 0x10, e.ctrl = state & 0x0C, e.alt = state & 0x03;
    held[vk] = e.key;
    push(e);
}

static void push_csi(const char *s, char last)      // ESC [ の後ろ（s は終わりの文字の前まで）
{
    static const short tilde[] = {
        0, K_HOME, K_INSERT, K_DELETE, K_END, K_PAGE_UP, K_PAGE_DOWN, K_HOME, K_END, 0, 0,
        K_F1, K_F1 + 1, K_F1 + 2, K_F1 + 3, K_F1 + 4, 0, K_F1 + 5, K_F1 + 6, K_F1 + 7, K_F1 + 8, K_F1 + 9, 0, K_F1 + 10, K_F1 + 11};
    int a[8] = {0}, n = 0;
    char mark = strchr("<=>?", *s) ? *s : 0;
    if (*s && mark)
        s++;
    for (const char *p = s; *p; p++) {
        if (*p >= '0' && *p <= '9' && a[n] < 100000)
            a[n] = a[n] * 10 + *p - '0';
        else if (*p == ';' && n < 7)
            n++;
    }
    int mods = a[1] > 1 ? a[1] - 1 : 0;
    if (mark == '<' && (last == 'M' || last == 'm')) {
        push_mouse(a[0], a[1], a[2], last == 'm');
    } else if (mark == '?' && last == 'c') {
        for (int i = 0; i <= n; i++)
            term.has_sixel |= a[i] == 4 && i > 0;
        term.got_da = true;
    } else if (mark == '?' && last == 'y') {        // 使えると答えたら、マウスの位置を点で、キーは放したことも
        if (a[0] == 1016)
            term.pixel_mouse = a[1] == 1 || a[1] == 2;
        if (a[0] == 9001)
            term.key_up = a[1] == 1 || a[1] == 2;
    } else if (mark) {
        return;
    } else if (last == '_') {
        push_win32(a);
    } else if (last == 'n') {
        if (term.waiting) {
            int64_t now = term_now_ms();
            int64_t from = term.answered > term.sent[0] ? term.answered : term.sent[0];     // 前の絵が済んでから、この絵にかかった分
            term.each += ((now - from < 150 ? now - from : 150) - term.each) / 8;
            term.answered = now;
            term.lag = now - term.sent[0];
            term.least = term.least && term.least < term.lag ? term.least + (term.lag - term.least) * 0.02 : term.lag;
            term.queued += (term.lag - term.least - term.queued) / 8;
            term_trace('A', term.lag);
            term.waiting--;
            memmove(term.sent, term.sent + 1, term.waiting * sizeof *term.sent);
        }
        term.asked = term_now_ms();
    } else if (last == 't' && a[0] == 6) {
        if (a[1] >= 4 && a[1] <= 100 && a[2] >= 2 && a[2] <= 60 && (a[1] != term.cell_h || a[2] != term.cell_w)) {
            term.cell_h = a[1], term.cell_w = a[2];
            term.src_w = 0;                              // 置き直す
        }
    } else if (last == '~' && a[0] < 25 && tilde[a[0]]) {
        push_key(tilde[a[0]], 0, mods);
    } else if (last >= 'A' && last <= 'D') {
        push_key((int[]){K_UP, K_DOWN, K_RIGHT, K_LEFT}[last - 'A'], 0, mods);
    } else if (last == 'H' || last == 'F') {
        push_key(last == 'H' ? K_HOME : K_END, 0, mods);
    } else if (last == 'R' && term.row_is < 0) {        // カーソルの位置を聞いている間だけ（ほかでは F3）
        term.row_is = a[0];
    } else if (last >= 'P' && last <= 'S') {
        push_key(K_F1 + last - 'P', 0, mods);
    } else if (last == 'Z') {
        push_key(K_TAB, 0, 1);
    }
}

static int parse_one(const uint8_t *s, int n, int mods)         // 1 つ分を読んで、使ったバイトの数。足りなければ 0
{
    int c = s[0];
    if (c == 0x1B) {
        if (n == 1) {
            if (term_now_ms() - in_time < 40)            // 続きが来るかもしれない
                return 0;
            push_key(K_ESC, 0, mods);
            return 1;
        }
        if (s[1] == '[' || s[1] == 'O') {
            for (int i = 2; i < n; i++) {
                if (s[i] < 0x40 || s[i] > 0x7E)
                    continue;
                char arg[64];
                int len = i - 2 < 63 ? i - 2 : 63;
                memcpy(arg, s + 2, len);
                arg[len] = '\0';
                push_csi(arg, s[i]);
                return i + 1;
            }
            if (n < 64 && term_now_ms() - in_time < 200)
                return 0;
            return n;
        }
        if (s[1] == 0x1B) {
            push_key(K_ESC, 0, 0);
            return 1;
        }
        int k = parse_one(s + 1, n - 1, mods | 2);  // Alt を押しながら
        return k ? k + 1 : 0;
    }
    if (c == 3)
        push((TermEvent){.type = TERM_QUIT});
    else if (c == '\r' || c == '\n')
        push_key(K_ENTER, 0, mods);
    else if (c == '\t')
        push_key(K_TAB, 0, mods);
    else if (c == 0x7F || c == '\b')
        push_key(K_BACKSPACE, 0, mods);
    else if (c > 0 && c < 27)
        push_key(c - 1 + 'A', 0, mods | 4);
    else if (c >= ' ' && c < 0x7F)
        push_char(c, mods);
    else if (c >= 0xC0) {                           // UTF-8
        int len = c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : 2, u = c & (0x7F >> len);
        if (n < len)
            return term_now_ms() - in_time < 40 ? 0 : n;
        for (int i = 1; i < len; i++)
            u = u << 6 | (s[i] & 0x3F);
        push_key(0, u, mods);
        return len;
    }
    return 1;
}

static void read_in(void)
{
    if (term.tty) {
        while (in_len < (int)sizeof(in) && poll(&(struct pollfd){.fd = 0, .events = POLLIN}, 1, 0) > 0) {
            ssize_t n = read(0, in + in_len, sizeof(in) - in_len);
            if (n <= 0) {
                if (n == 0)
                    push((TermEvent){.type = TERM_QUIT});
                break;
            }
            term_trace('I', n);
            in_len += n;
            in_time = term_now_ms();
        }
    }
    int at = 0;
    for (int k; at < in_len && (k = parse_one(in + at, in_len - at, 0)); )
        at += k;
    memmove(in, in + at, in_len - at);
    in_len -= at;
}

void term_read_size(void)
{
    struct winsize ws = {0};
    const char *c = getenv("COLUMNS"), *l = getenv("LINES");
    if (term.tty && ioctl(1, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 1 && ws.ws_row > 1) {
        term.cols = ws.ws_col;
        term.rows = ws.ws_row;
    } else {
        term.cols = c && atoi(c) > 1 ? atoi(c) : 80;
        term.rows = l && atoi(l) > 1 ? atoi(l) : 24;
    }
}

void term_on_resize(int sig) { (void)sig; resized = 1; }

bool term_event(TermEvent *e)
{
    if (resized) {
        resized = 0;
        term_read_size();
        term.src_w = 0;
        push((TermEvent){.type = TERM_RESIZE});
        term_put("\033[16t");                            // 文字の大きさも変わったかもしれない
        term_send();
    }
    if (q_head == q_tail)
        read_in();
    if (q_head == q_tail)
        return false;
    *e = queue[q_head++ % 256];
    return true;
}

void term_unget(const TermEvent *e) { queue[--q_head % 256] = *e; }

void term_wait(int ms)
{
    if (term.tty && q_head == q_tail && !resized)
        poll(&(struct pollfd){.fd = 0, .events = POLLIN}, 1, in_len ? 5 : ms);
    read_in();
}
