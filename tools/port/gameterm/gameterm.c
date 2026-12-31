// ゲームの画面・キー・マウスを端末につなぐ（gameterm.h）
#define _GNU_SOURCE
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "termscreen_int.h"
#include "gameterm.h"

int gt_shown;
static bool opened;
static void (*map_key)(int key, int out[2]);
static void (*on_quit)(void);

void gt_open(void)
{
    if (opened)
        return;
    opened = true;
    fflush(stdout);
    term_open();
}

void gt_close(void)
{
    term_close();
}

bool gt_tty(void)
{
    return term.is_open && term.tty;
}

// ---- 絵 ----

static int bw = 320, bh = 240;          // 出す大きさ
static bool sized;                      // 今の窓に合わせてある
static const char *scale_name;

static void choose_size(int rows)          // rows: ゲームの絵の縦の点の数
{
    int w, h;
    const char *e = scale_name ? getenv(scale_name) : NULL;
    term_size(&w, &h);
    double s = fmin(w / 320.0, h / 240.0), most = e ? atof(e) : 0;
    if (most >= 1 && s > most)
        s = most;
    s = fmax(1, fmin(12, s));           // 1 倍より小さくは、term_show_indexed が縮める
    bw = 320 * s;
    bh = 240 * s;
    int k = rows ? bh / rows : 0;       // ちょうど何倍かなら、縦の引き伸ばしを端末に任せられる。1 割ほどまでなら小さくしても
    if (term.tall && k > 1 && k * rows > bh * 0.88) {
        bh = k * rows;
        bw = bh * 4 / 3;
    }
}

void gt_best(int min_w, int *w, int *h, const char *scale_env)
{
    *w = min_w, *h = min_w * 3 / 4;
    gt_open();
    if (!term.is_open || !term.tall)
        return;
    scale_name = scale_env;
    choose_size(0);
    int k = bh / *h;
    if (k > 1) {
        *h = bh / k / 6 * 6;            // 6 行の帯が余らないように
        *w = *h * 4 / 3 / 8 * 8;
        *w = *w < min_w ? min_w : *w;
    }
    sized = false;
}

void gt_show(const uint8_t *pix, int w, int h, const uint32_t pal[256], const char *scale_env)
{
    static int rows;
    scale_name = scale_env;
    gt_open();
    if (!term.is_open)
        return;
    if (!sized || rows != h)
        choose_size(rows = h);
    sized = true;
    if (!term_ready())
        term_wait(0);                   // 絵の答えを読む（ゲームがしばらくキーを読みに来ないとき）
    if (!term_ready() || !term_even())
        return;
    term_show_indexed(pix, w, h, pal, bw > w ? bw : w, bh > h ? bh : h);
    gt_shown++;
}

// ---- 音 ----

static struct { const GtNote *notes; int n, sent; double step, start; } playing;
static double note_room = 3, room_at;  // 今鳴らしてよい音の数（1 秒に 5 つずつ戻り、3 つまで）
static double now_s(void);

void gt_play(const GtNote *notes, int n, double step)
{
    playing.notes = notes, playing.n = n, playing.step = step;
    playing.sent = 0;
    playing.start = now_s();
}

bool gt_playing(void) { return playing.notes; }
void gt_quiet(void) { playing.notes = NULL; }

// Windows Terminal は、鳴り終わるまで次の表示をしない（休みの間も）。休みは送らず、こちらで間をあける。端末の答えが遅れていれば、
// その音は鳴らさない（絵が遅れていくので）
void gt_sound(void)
{
    if (!gt_tty())
        return;
    double now = now_s();
    note_room = fmin(3, note_room + (now - room_at) * 5);
    room_at = now;
    if (playing.notes) {
        int at = (now - playing.start + (playing.step < 0.04 ? 0.03 : 0)) / playing.step;       // 続けて鳴らすなら、少し先まで
        for (int i = playing.sent; i <= at && i < playing.n; i++) {
            const GtNote *t = &playing.notes[i];
            playing.sent = i + 1;
            if (!t->note || !t->volume || i < at - 1 || note_room < 1 || (term.waiting && term_now_ms() - term.sent[0] > 120))
                continue;
            char s[32];
            snprintf(s, sizeof s, "\033[%d;1;%d,~", t->volume, t->note);
            term_put_soon(s);
            note_room--;
        }
        if (playing.sent >= playing.n && at >= playing.n)
            playing.notes = NULL;
    }
    term_put_soon(NULL);
}

// ---- キー ----

void gt_keys(void (*map)(int key, int out[2]), void (*quit)(void))
{
    map_key = map;
    on_quit = quit;
}

static double now_s(void)
{
    return term_now_ms() / 1000.0;
}

// ゲームのキーごとの、押しているかと、放す時刻。放したことが届かない端末では、少しの間だけ押したことにする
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

static void press_all(int term_key, bool exact, double now)
{
    int to[2] = {0, 0};
    map_key(term_key, to);
    press(to[0], exact, now);
    press(to[1], exact, now);
}

// ---- マウス: 端末は、窓の中の位置だけを知らせる ----

static struct {
    bool seen, aim;
    double x, y, at;                    // 最後の位置（絵の点で）と時刻
    double at_x, at_y;                  // 最後に横・縦に動いた時刻
    double dx, dy;                      // まだ渡していない動き
    int held, pulse;
} mouse;

// 窓の端まで動かしたら -1（左・上）・1（右・下）。その先へは動かせないので、少しの間、同じ向きに動き続ける
static int at_edge(double pos, int src, int tile, int pic, int first, int count)
{
    double cell = (double)src * tile / pic, n = first + pos / cell;     // cell は 1 ますの大きさ（絵の点で）
    return n < 1.5 ? -1 : n > count - 1.5 ? 1 : 0;
}

static void mouse_event(const TermEvent *e, double now)
{
    if (e->type == TERM_MOVE) {
        double dx = e->x - mouse.x, dy = e->y - mouse.y, gap = now - mouse.at;
        // 初めてと、窓の外を回って別の所から入ったとき（間があいて飛んだ）は、動きに数えない
        if (mouse.seen && !(gap > 0.3 && fabs(dx) > bw * 0.15)) {
            double unit = fmin(bw, 640);        // 絵が大きくても、手ごたえは同じに
            mouse.dx += dx / unit;
            mouse.dy += dy / unit;
        }
        if (dx)
            mouse.at_x = now;
        if (dy)
            mouse.at_y = now;
        mouse.at = now;
        mouse.aim = true;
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

bool gt_mouse(GtMouse *m)
{
    *m = (GtMouse){0};
    if (!term.is_open || !term.src_w || !term.pic_w)
        return false;
    double now = now_s();
    m->dx = mouse.dx, m->dy = mouse.dy;
    if (mouse.seen && now - mouse.at_x < 2)
        m->edge_x = at_edge(mouse.x, term.src_w, term.tile_w, term.pic_w, term.pic_x, term.cols);
    if (mouse.seen && now - mouse.at_y < 2)
        m->edge_y = at_edge(mouse.y, term.src_h, term.tile_h, term.pic_h, term.pic_y, term.rows);
    m->held = mouse.held;
    m->pulse = mouse.pulse;
    m->aim = mouse.aim;
    m->x = fmax(0, fmin(1, mouse.x / term.src_w));
    m->y = fmax(0, fmin(1, mouse.y / term.src_h));
    m->still = now - mouse.at;
    mouse.dx = mouse.dy = 0;
    mouse.pulse = 0;
    return true;
}

double gt_turn(const GtMouse *m, double u)
{
    double v = fmax(0, fmin(1, fabs(u)) - 0.5) * 2;
    return m->aim && m->still < 2 ? copysign(v * v, u) : 0;
}

bool gt_key(int *down, int *key)
{
    double now = now_s();
    TermEvent e;
    int to[2] = {0, 0};
    gt_open();
    while (term_event(&e)) {
        switch (e.type) {
        case TERM_KEY:
            if (e.key == 262 || e.key == 263)       // 左右の矢印キー
                mouse.aim = false;
            if (e.shift)
                press_all(340, false, now);
            if (e.ctrl)
                press_all(341, false, now);
            press_all(e.key, e.exact, now);
            break;
        case TERM_KEY_UP:
            map_key(e.key, to);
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
            sized = false;              // 次に出すときに決め直す
            break;
        case TERM_QUIT:
            on_quit();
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
        return false;
    *key = queue[q_head % 64].key;
    *down = queue[q_head++ % 64].down;
    return true;
}
