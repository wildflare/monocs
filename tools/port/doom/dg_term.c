// DOOM の画面・キー・マウスを、端末の部品（tools/port/gameterm）につなぐ
#include <math.h>
#include <stdbool.h>
#include "gameterm.h"
#include "doomkeys.h"
#include "dg.h"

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

void dgt_show(const uint8_t *screen, const uint32_t palette[256])
{
    gt_show(screen, 320, 200, palette, "DOOM_SCALE");       // DOOM の点は縦長（320×200 を 4:3 の画面に出していた）
}

int dgt_key(int *pressed, unsigned char *key)
{
    int k;
    gt_keys(doom_keys, dgd_quit);
    if (!gt_key(pressed, &k))
        return 0;
    *key = k;
    return 1;
}

// ためた動きから 1 コマ分を取る。半分ずつ（ます単位で届く端末でも、なめらかに）、limit まで
static double take(double *left, double limit)
{
    double out = fabs(*left) < 48 ? *left : *left / 2;
    out = fmax(-limit, fmin(limit, out));
    *left -= out;
    return out;
}

#define HALF_TURN   4096                // DOOM のマウスの値で 180 度

static GtMouse m;                       // 最後に聞いたもの

double dgt_aim(void)
{
    return m.aim ? m.x * 2 - 1 : 0;
}

int dgt_mouse(int menu, int relative, int strafe, int *buttons, int *dx, int *dy)
{
    static double turn_left, walk_left, up_left;    // まだ渡していない動き（up はメニュー用）
    static int sent;                                // 最後に渡したボタン
    if (!gt_mouse(&m))
        return 0;
    if (relative || (strafe && m.held & 2))
        turn_left += m.dx * HALF_TURN;              // 絵の幅で半回転（右を押している間は、横歩きの量）
    walk_left = fmax(-200, fmin(200, walk_left - m.dy * HALF_TURN));    // 止めたら、すぐ止まるように
    up_left -= m.dy * 320;
    double turn = take(&turn_left, 1e9), walk = take(&walk_left, 50);   // 50 は走る速さ
    if (relative)
        turn += m.edge_x * 90;                      // 1 秒に約 140 度
    else if (!(strafe && m.held & 2))
        turn += gt_turn(&m, m.x * 2 - 1) * 130;     // 矢印が端のほうにあれば、そちらへ（1 秒に 200 度まで）
    walk -= m.edge_y * 25;                          // 歩く速さ
    *dx = (int)lround(turn);
    *dy = (int)lround(menu ? up_left : walk);
    up_left = 0;
    *buttons = m.held | m.pulse;
    int change = *dx || *dy || *buttons != sent;
    sent = *buttons;
    return change;
}
