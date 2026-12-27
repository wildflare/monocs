// DOOM の画面とキーを端末につなぐ（raylib のために作った termscreen.c・termkeys.c の上）
#define _GNU_SOURCE
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "termscreen_int.h"
#include "doomkeys.h"
#include "dg.h"

#define SW 320
#define SH 200

int dgt_shown;
static bool opened;

static void open_term(void)
{
    if (opened)
        return;
    opened = true;
    fflush(stdout);
    term_open();
}

void dgt_close(void)
{
    term_close();
}

int dgt_tty(void)
{
    return term.is_open && term.tty;
}

// ---- 絵 ----

// DOOM の点は縦長（320×200 を 4:3 の画面に出していた）なので、縦を 1.2 倍して 320k × 240k にする。k は端末に入る
// いちばん大きなもの（MAX_K まで。DOOM_SCALE で決められる）
#define MAX_K 2

static uint32_t *big;
static int k, bw, bh;
static uint8_t last[SW * SH];           // 前に出した絵
static uint32_t last_palette[256];

static void choose_size(void)
{
    int w, h, n = 1;
    const char *e = getenv("DOOM_SCALE");
    term_size(&w, &h);
    while (n < MAX_K && w >= SW * (n + 1) && h >= 240 * (n + 1))
        n++;
    if (e && atoi(e) >= 1 && atoi(e) <= 4)
        n = atoi(e);                    // 入らなければ termscreen.c が縮める
    if (n == k)
        return;
    k = n, bw = SW * k, bh = 240 * k;
    free(big);
    big = malloc(bw * bh * sizeof *big);
    if (!big)
        abort();
    memset(last_palette, 0xFF, sizeof last_palette);
}

void dgt_show(const uint8_t *screen, const uint32_t palette[256])
{
    static uint64_t rows[240 * 4];
    open_term();
    if (!term.is_open)
        return;
    if (!k)
        choose_size();
    if (!term_ready())
        return;
    bool all = memcmp(palette, last_palette, sizeof last_palette) != 0;
    int shift = 0;                      // 1 ビットが横 1 << shift 点（64 ビットで足りるように）
    while (bw >> shift > 64)
        shift++;
    for (int y = 0; y < bh; y++) {      // big は下の行から
        int sy = y * SH / bh;
        const uint8_t *s = screen + sy * SW, *o = last + sy * SW;
        uint32_t *d = big + (size_t)(bh - 1 - y) * bw;
        uint64_t *m = &rows[bh - 1 - y];
        if (y && (y - 1) * SH / bh == sy) {     // 上と同じ行
            *m = m[1];
            if (*m)
                memcpy(d, d + bw, bw * sizeof *d);
            continue;
        }
        *m = 0;
        for (int x = 0; x < SW; x += 8) {
            if (!all && !memcmp(s + x, o + x, 8))
                continue;
            for (int b = x * k >> shift; b <= ((x + 8) * k - 1) >> shift; b++)
                *m |= 1ull << b;
            uint32_t *p = d + x * k;
            for (int i = 0; i < 8; i++)
                for (int j = 0; j < k; j++)
                    *p++ = palette[s[x + i]];
        }
    }
    memcpy(last, screen, sizeof last);
    memcpy(last_palette, palette, sizeof last_palette);
    term_show(big, bw, bh, rows, shift);
    dgt_shown++;
}

// ---- 音 ----

void dgt_note(int volume, int note)
{
    char s[32];
    snprintf(s, sizeof s, "\033[%d;1;%d,~", note ? volume : 0, note);
    term_put(s);
    term_send();
}

// ---- キー ----

static double now_s(void)
{
    return term_now_ms() / 1000.0;
}

// DOOM のキーごとの、押しているかと、放す時刻。放したことが届かない端末では、少しの間だけ押したことにする
// （押し続けると同じキーが続けて届くので、つながる）。届く端末でも、1 コマ（1/35 秒）の間は押したままにする
static struct { bool down; double at, until; } keys[256];
static struct { unsigned char key; bool down; } queue[64];
static unsigned q_head, q_tail;

static void put(int key, bool down)
{
    if (q_tail - q_head < 64) {
        queue[q_tail % 64].key = key;
        queue[q_tail++ % 64].down = down;
    }
}

static void press(int key, bool exact, double now)
{
    if (!key)
        return;
    if (!keys[key].down) {
        put(key, true);
        keys[key].down = true;
        keys[key].at = now;
    }
    keys[key].until = exact ? HUGE_VAL : now + 0.15;
}

static void release(int key, double now)
{
    if (key && keys[key].down)
        keys[key].until = fmax(now, keys[key].at + 0.06);
}

// 端末のキーを、DOOM のキー 2 つまでに（文字のキーはそのまま送り、WASD などは動きのキーにもする）
static void doom_keys(int key, int out[2])
{
    static const struct { short from; unsigned char to; } map[] = {
        {256, KEY_ESCAPE}, {257, KEY_ENTER}, {258, KEY_TAB}, {259, KEY_BACKSPACE}, {262, KEY_RIGHTARROW}, {263, KEY_LEFTARROW},
        {264, KEY_DOWNARROW}, {265, KEY_UPARROW}, {300, KEY_F11}, {301, KEY_F12}, {340, KEY_RSHIFT}, {341, KEY_FIRE},
        {342, KEY_RALT}, {260, KEY_INS}, {261, KEY_DEL}, {266, KEY_PGUP}, {267, KEY_PGDN}, {268, KEY_HOME}, {269, KEY_END}};
    out[0] = out[1] = 0;
    if (key >= 290 && key < 300) {
        out[0] = KEY_F1 + key - 290;
    } else if (key > ' ' && key < 127) {
        out[0] = key >= 'A' && key <= 'Z' ? key + 32 : key;
        out[1] = key == 'W' ? KEY_UPARROW : key == 'S' ? KEY_DOWNARROW : key == 'A' ? KEY_STRAFE_L : key == 'D' ? KEY_STRAFE_R :
            key == 'F' || key == 'J' ? KEY_FIRE : key == 'E' ? KEY_USE : key == ',' ? KEY_STRAFE_L : key == '.' ? KEY_STRAFE_R : 0;
    } else if (key == ' ') {
        out[0] = ' ', out[1] = KEY_USE;
    } else {
        for (unsigned i = 0; i < sizeof map / sizeof *map; i++)
            if (map[i].from == key)
                out[0] = map[i].to;
    }
}

// ---- マウス: 端末は、窓の中の位置だけを知らせる ----

static struct {
    bool seen;
    double x, y, at;                    // 最後の位置（絵の点）と時刻
    double turn, up;                    // まだ渡していない動き
    int held, pulse;                    // 押しているボタンと、前に渡してから押したもの
    int sent;                           // 最後に渡したボタン
} mouse;

#define HALF_TURN   4096                // DOOM のマウスの値で 180 度

// 窓の左右の端まで動かしたら -1・1（その先へは動かせないので、少しの間、同じ向きに回り続ける）
static int at_edge(void)
{
    double cell = (double)term.src_w * term.tile_w / term.pic_w;    // 1 ますの幅（絵の点で）
    double col = term.pic_x + mouse.x / cell;
    return col < 1.5 ? -1 : col > term.cols - 1.5 ? 1 : 0;
}

static void mouse_event(const TermEvent *e, double now)
{
    if (e->type == TERM_MOVE) {
        double dx = e->x - mouse.x, dy = e->y - mouse.y, gap = now - mouse.at;
        // 初めてと、窓の外を回って別の所から入ったとき（間があいて飛んだ）は、動きに数えない
        if (mouse.seen && !(gap > 0.3 && fabs(dx) > bw * 0.15)) {
            mouse.turn += dx * HALF_TURN / bw;      // 絵の幅で半回転
            mouse.up -= dy * 240 / bh;
        }
        if (!mouse.seen || dx || dy)
            mouse.at = now;
        mouse.seen = true, mouse.x = e->x, mouse.y = e->y;
    } else if (e->type == TERM_WHEEL) {
        mouse.pulse |= e->y > 0 ? 8 : e->y < 0 ? 16 : 0;
    } else {
        int bit = 1 << e->key;
        mouse.held = e->type == TERM_DOWN ? mouse.held | bit : mouse.held & ~bit;
        if (e->type == TERM_DOWN)
            mouse.pulse |= bit;
    }
}

int dgt_mouse(int *buttons, int *dx, int *dy)
{
    if (!term.is_open || !term.src_w || !term.pic_w || !bw)
        return 0;
    double out = fabs(mouse.turn) < 48 ? mouse.turn : mouse.turn / 2;       // ます単位で届く端末でも、なめらかに
    mouse.turn -= out;
    if (mouse.seen && now_s() - mouse.at < 2)
        out += at_edge() * 90;          // 1 秒に約 140 度
    *dx = (int)lround(out);
    *dy = (int)mouse.up;
    mouse.up -= *dy;
    *buttons = mouse.held | mouse.pulse;
    mouse.pulse = 0;
    bool change = *dx || *dy || *buttons != mouse.sent;
    mouse.sent = *buttons;
    return change;
}

int dgt_key(int *pressed, unsigned char *key)
{
    double now = now_s();
    TermEvent e;
    int to[2];
    open_term();
    while (term_event(&e)) {
        switch (e.type) {
        case TERM_KEY:
            if (e.shift)
                press(KEY_RSHIFT, false, now);
            if (e.ctrl)
                press(KEY_FIRE, false, now);
            doom_keys(e.key, to);
            press(to[0], e.exact, now);
            press(to[1], e.exact, now);
            break;
        case TERM_KEY_UP:
            doom_keys(e.key, to);
            release(to[0], now);
            release(to[1], now);
            break;
        case TERM_MOVE:
        case TERM_DOWN:
        case TERM_UP:
        case TERM_WHEEL:
            mouse_event(&e, now);
            break;
        case TERM_RESIZE:
            choose_size();
            break;
        case TERM_QUIT:
            dgd_quit();
            break;
        default:
            break;
        }
    }
    for (int i = 0; i < 256; i++)
        if (keys[i].down && keys[i].until < now) {
            keys[i].down = false;
            put(i, false);
        }
    if (q_head == q_tail)
        return 0;
    *key = queue[q_head % 64].key;
    *pressed = queue[q_head++ % 64].down;
    return 1;
}
