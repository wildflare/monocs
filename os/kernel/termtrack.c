// 端末とアプリの間を流れるものから、端末の様子を覚える: アプリが端末に送ったモード（出力）と、押したままのマウスの
// ボタン（入力）。telnet・ssh のつなぎ直し・引き継ぎ（contap.c）と、アプリの終わり（os/slimcc/run.c）で使う

#include <stdio.h>
#include <string.h>
#include "contap.h"
#include "uart.h"

// ---- 端末のモードの覚え ----
// アプリが端末に送ったモード（代わりの画面、マウス、括弧付き貼り付け、キーパッド、modifyOtherKeys、カーソルの表示）を
// コンソールの出力から読み取って覚え、写しを開く・引き継ぐときに新しい端末へ送り直す（tmux・screen と同じ考え）。
// 送り直さないと、引き継いだ端末はマウス・貼り付け・Alt 付きのキーなどを送ってこない（mi が直接 printf するものも）。
// uart_write が送信のロックの中で呼ぶ（contap_track）
static const uint16_t track_modes[] = {1049, 1047, 47, 1, 25, 1000, 1002, 1003, 1004, 1005, 1006, 1015, 2004};
#define NTRACK (sizeof track_modes / sizeof track_modes[0])
static uint8_t mode_state[NTRACK];      // 0 知らない、1 h（入れた）、2 l（切った）
static uint8_t keypad_app;              // 1 ESC =、2 ESC >
static int8_t mok_level = -1;           // modifyOtherKeys（CSI > 4 ; n m）。-1 知らない
static uint8_t tr_state;                // 0 ふつう、1 ESC の後、2 CSI の中
static char tr_par[24];
static uint8_t tr_len;

static void track_csi(char final)
{
    if (tr_len > 0 && tr_par[0] == '?' && (final == 'h' || final == 'l')) {
        int v = 0;
        bool have = false;
        for (int i = 1; i <= tr_len; i++) {
            char c = i < tr_len ? tr_par[i] : ';';
            if (c >= '0' && c <= '9') {
                v = v * 10 + (c - '0');
                have = true;
            } else if (c == ';') {
                for (unsigned k = 0; have && k < NTRACK; k++)
                    if (track_modes[k] == v)
                        mode_state[k] = final == 'h' ? 1 : 2;
                v = 0;
                have = false;
            } else {
                return;
            }
        }
    } else if (final == 'm' && tr_len >= 3 && tr_par[0] == '>' && tr_par[1] == '4') {
        int v = 0;
        if (tr_par[2] != ';')
            return;
        for (int i = 3; i < tr_len; i++) {
            if (tr_par[i] < '0' || tr_par[i] > '9')
                return;
            v = v * 10 + (tr_par[i] - '0');
        }
        mok_level = (int8_t)(v > 9 ? 9 : v);
    }
}

static void track_char(char c)
{
    switch (tr_state) {
    case 0:
        if (c == 0x1b)
            tr_state = 1;
        return;
    case 1:
        tr_state = 0;
        if (c == '[') {
            tr_state = 2;
            tr_len = 0;
        } else if (c == '=') {
            keypad_app = 1;
        } else if (c == '>') {
            keypad_app = 2;
        } else if (c == 0x1b) {
            tr_state = 1;
        }
        return;
    default:
        if (c >= 0x40 && c <= 0x7e) {
            track_csi(c);
            tr_state = 0;
        } else if (c == 0x1b) {
            tr_state = 1;
        } else if (tr_len < sizeof tr_par) {
            tr_par[tr_len++] = c;
        } else {
            tr_state = 0;       // 長すぎる: 覚えているものとは関係ない
        }
        return;
    }
}

static uint32_t out_count;

uint32_t contap_output_count(void)
{
    return out_count;
}

bool contap_output_idle(void)
{
    return tr_state == 0;
}

void contap_track(const char *s, size_t n)
{
    out_count++;
    for (const char *e = s + n; s < e; s++) {
        if (tr_state == 0 && n == 1 && *s != 0x1b)
            return;
        if (tr_state == 0 && !(s = memchr(s, 0x1b, (size_t)(e - s))))
            return;             // ふつうの文字だけ
        track_char(*s);
    }
}

static void add_str(char *b, size_t *n, size_t size, const char *s)
{
    while (*s && *n + 1 < size)
        b[(*n)++] = *s++;
    b[*n] = '\0';
}

static void add_mok(char *b, size_t *n, size_t size, int level)
{
    char t[16];
    snprintf(t, sizeof t, "\x1b[>4;%dm", level);
    add_str(b, n, size, t);
}

static void add_mode(char *b, size_t *n, size_t size, unsigned mode, bool on)
{
    char t[16];
    snprintf(t, sizeof t, "\x1b[?%u%c", mode, on ? 'h' : 'l');
    add_str(b, n, size, t);
}

// 覚えているモードを、新しい端末に送る文字列にする。代わりの画面を先に
size_t term_modes_replay(char *b, size_t size)
{
    size_t n = 0;
    b[0] = '\0';
    for (unsigned k = 0; k < NTRACK; k++)
        if (mode_state[k] == 1 || (track_modes[k] == 25 && mode_state[k] == 2))
            add_mode(b, &n, size, track_modes[k], mode_state[k] == 1);
    if (keypad_app == 1)
        add_str(b, &n, size, "\x1b=");
    if (mok_level > 0)
        add_mok(b, &n, size, mok_level);
    return n;
}

// ---- アプリの終わりに端末のモードを戻す（2026-12-15。前は Monocs の小さな curses（os/curses）が、自分が入れたものを
// 戻していた。curses を本物の ncurses に 1 本化したので、上で覚えたモードで戻す。docs/simplify.md の B1）
static_assert(NTRACK <= sizeof ((TermModes *)0)->m, "TermModes が小さい");
static const TermModes *term_base;      // いま動いているいちばん内側のアプリが始まったときのモード

void term_modes_save(TermModes *t)
{
    for (unsigned k = 0; k < NTRACK; k++)
        t->m[k] = mode_state[k];
    t->keypad = keypad_app;
    t->mok = mok_level;
}

// 知らない（0）は端末の既定（カーソルの表示 25 だけが入っている）
static bool mode_on(unsigned k, uint8_t st)
{
    return st ? st == 1 : track_modes[k] == 25;
}

// t のときと違うモードを、t のときに戻す（送ったものは contap_track が覚え直す）。代わりの画面は最後に出る
// （戻した後の表示が元の画面に残るように）。例外の処理の中からも呼ぶ（uart_puts だけを使う）
void term_modes_restore(const TermModes *t)
{
    char b[256];
    size_t n = 0;
    b[0] = '\0';
    for (unsigned pass = 0; pass < 2; pass++)
        for (unsigned k = 0; k < NTRACK; k++) {
            bool is_alt = track_modes[k] == 1049 || track_modes[k] == 1047 || track_modes[k] == 47;
            if (is_alt != (pass == 1))
                continue;
            bool want = mode_on(k, t->m[k]);
            if (mode_on(k, mode_state[k]) != want) {
                if (pass == 0 && !n)
                    add_str(b, &n, sizeof b, "\x1b[0m");
                add_mode(b, &n, sizeof b, track_modes[k], want);
            }
        }
    if ((keypad_app == 1) != (t->keypad == 1))
        add_str(b, &n, sizeof b, t->keypad == 1 ? "\x1b=" : "\x1b>");
    int mok = t->mok > 0 ? t->mok : 0;
    if ((mok_level > 0 ? mok_level : 0) != mok)
        add_mok(b, &n, sizeof b, mok);
    if (n)
        uart_puts(b);
}

const TermModes *term_modes_base(const TermModes *base)
{
    const TermModes *old = term_base;
    term_base = base;
    return old;
}

void term_modes_restore_base(void)
{
    if (term_base)
        term_modes_restore(term_base);
}

// ---- 入力のマウスのボタンの覚え ----
// 写しから届いたマウスの知らせ（SGR: ESC [ < b ; x ; y M（押した）・m（離した）、X10: ESC [ M b x y）を読み、
// ボタンが押されたままかを覚える。押したまま接続が切れて引き継がれると、アプリ（ncurses）は押されたままだと
// 思い込むので、引き継いだときに「離した」を補う（contap.c の open_tap）。写しの入力はサービスのコア 3 だけが呼ぶ
static uint8_t in_state;                // 0 ふつう、1 ESC、2 ESC [、3 SGR の数、4〜6 X10 の 3 バイト
static char in_par[16];
static uint8_t in_len, x10[3];
static int mouse_down = -1;             // 押されているボタン（0〜2）。-1 は押されていない
static int mouse_x = 1, mouse_y = 1;
static bool mouse_sgr = true;

static void sgr_mouse(char final)
{
    int v[3] = {0, 0, 0}, i = 0;
    for (int k = 0; k < in_len; k++) {
        char c = in_par[k];
        if (c >= '0' && c <= '9')
            v[i] = v[i] * 10 + (c - '0');
        else if (c == ';' && i < 2)
            i++;
        else
            return;
    }
    if (i != 2)
        return;
    int b = v[0];
    mouse_sgr = true;
    mouse_x = v[1];
    mouse_y = v[2];
    if (b & 64)
        return;                         // ホイール（押したままにはならない）
    if (final == 'm')
        mouse_down = -1;
    else if (!(b & 32))                 // 動かしただけ（32）は数えない
        mouse_down = b & 3;
}

void term_mouse_track(const uint8_t *p, int n)
{
    for (int k = 0; k < n; k++) {
        uint8_t c = p[k];
        switch (in_state) {
        case 0:
            if (c == 0x1b)
                in_state = 1;
            break;
        case 1:
            in_state = c == '[' ? 2 : c == 0x1b ? 1 : 0;
            break;
        case 2:
            if (c == '<') {
                in_state = 3;
                in_len = 0;
            } else if (c == 'M') {
                in_state = 4;
            } else {
                in_state = c == 0x1b ? 1 : 0;
            }
            break;
        case 3:
            if (c == 'M' || c == 'm') {
                sgr_mouse((char)c);
                in_state = 0;
            } else if (in_len < sizeof in_par && ((c >= '0' && c <= '9') || c == ';')) {
                in_par[in_len++] = (char)c;
            } else {
                in_state = c == 0x1b ? 1 : 0;
            }
            break;
        default:                        // X10: 3 バイト（32 を足した値）
            x10[in_state - 4] = c;
            if (++in_state == 7) {
                int b = x10[0] - 32;
                mouse_sgr = false;
                mouse_x = x10[1] - 32;
                mouse_y = x10[2] - 32;
                if (!(b & 64) && !(b & 32))
                    mouse_down = (b & 3) == 3 ? -1 : b & 3;
                in_state = 0;
            }
            break;
        }
    }
}

// 引き継ぐとき: 押されたままなら「離した」をアプリに渡す。読みかけのシーケンスは捨てる
void term_mouse_release(void)
{
    in_state = 0;
    if (mouse_down < 0)
        return;
    char b[32];
    int n = 0;
    if (mouse_sgr) {
        n = snprintf(b, sizeof b, "\x1b[<%d;%d;%dm", mouse_down, mouse_x, mouse_y);
    } else {
        b[0] = 0x1b, b[1] = '[', b[2] = 'M', b[3] = 32 + 3;
        b[4] = (char)(32 + (mouse_x < 223 ? mouse_x : 223));
        b[5] = (char)(32 + (mouse_y < 223 ? mouse_y : 223));
        n = 6;
    }
    mouse_down = -1;
    uart_rx_push(b, (size_t)n);
}
