// ゲームの画面・キー・マウスを端末につなぐ部品（DOOM と Quake が使う。lib/raylib の termscreen.c・termkeys.c の上）
#ifndef GAMETERM_H
#define GAMETERM_H
#include <stdbool.h>
#include <stdint.h>

void gt_open(void);
void gt_close(void);                    // 端末を元に戻す（何度呼んでもよい）
bool gt_tty(void);
// 1 点 1 バイトの色の番号の絵を、4:3 で端末に入るいちばん大きな大きさに広げて出す（色は 0xBBGGRR）。端末が前の絵を
// 描き終えていなければ、出さずに戻る。scale_env は、320×240 の何倍までかを決める環境変数の名前
void gt_show(const uint8_t *pix, int w, int h, const uint32_t pal[256], const char *scale_env);
extern int gt_shown;                    // 出した絵の数
void gt_note(int volume, int note);     // 端末の簡単な音（1/32 秒）

// キー: 端末のキー（raylib の番号）を、ゲームのキー 2 つまでに直す関数と、終わる（Ctrl-C など）ときの関数を渡しておく
void gt_keys(void (*map)(int key, int out[2]), void (*quit)(void));
bool gt_key(int *down, int *key);       // ゲームのキーが押された・放されたのを 1 つずつ。なければ false

// マウス: 動いた量を、絵の幅（640 点まで）を 1 として返す。窓の端まで動かしたら、少しの間、同じ向きに動き続ける
typedef struct {
    double dx, dy;                      // 前に呼んでから動いた量（右・下が正）
    int edge_x, edge_y;                 // 窓の端にいて動き続ける向き（-1・0・1）
    int held, pulse;                    // 押しているボタンと、前に呼んでから押したもの（1 左、2 右、4 中、8・16 ホイール）
} GtMouse;
bool gt_mouse(GtMouse *m);              // 端末でなければ false
#endif
