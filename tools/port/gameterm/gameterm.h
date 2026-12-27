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
// 計算する絵の大きさを変えられるゲームのために: 横 min_w・縦 min_w * 3 / 4 以上で、窓にちょうど何倍かで収まり、縦の引き伸ばしを端末に
// 任せられる（送る量が半分ほどになる）大きさ。端末ができなければ min_w のまま。窓の大きさが変わったら変わる
void gt_best(int min_w, int *w, int *h, const char *scale_env);
extern int gt_shown;                    // 出した絵の数

// 音: 端末の簡単な音（DECPS。一度に 1 音、1/32 秒ずつ）を並べて鳴らす。前の音は止める。鳴っている間は絵が出ない端末が
// あるので、最小限に（1 秒に 5 つまで。続けては 3 つまで）
typedef struct { uint8_t note, volume; } GtNote;            // 1〜25 が C5〜C7（0 は休み）、1〜7
void gt_play(const GtNote *notes, int n, double step);      // step 秒ごとに 1 つ（1/32 なら続けて鳴る）。notes は写さない
bool gt_playing(void);
void gt_quiet(void);
void gt_sound(void);                    // 1 コマに 1 回呼ぶ: 時の来た音を送る

// キー: 端末のキー（raylib の番号）を、ゲームのキー 2 つまでに直す関数と、終わる（Ctrl-C など）ときの関数を渡しておく
void gt_keys(void (*map)(int key, int out[2]), void (*quit)(void));
bool gt_key(int *down, int *key);       // ゲームのキーが押された・放されたのを 1 つずつ。なければ false

// マウス: 動いた量を、絵の幅（640 点まで）を 1 として返す。窓の端まで動かしたら、少しの間、同じ向きに動き続ける
typedef struct {
    double dx, dy;                      // 前に呼んでから動いた量（右・下が正）
    int edge_x, edge_y;                 // 窓の端にいて動き続ける向き（-1・0・1）
    bool aim;                           // 矢印の場所を狙う（矢印キーで向きを変えた後は、次に動かすまで false）
    double x, y;                        // 矢印の場所（絵の左上が 0,0、右下が 1,1。外なら端）
    double still;                       // 動かさなくなってからの秒数
    int held, pulse;                    // 押しているボタンと、前に呼んでから押したもの（1 左、2 右、4 中、8・16 ホイール）
} GtMouse;
bool gt_mouse(GtMouse *m);              // 端末でなければ false
// 矢印が真ん中から u（-1〜1。端が 1）離れているとき、向きを変える速さ（-1〜1）。半分より内側では変えない（狙うだけ）。
// 2 秒動かさなければ止める（窓の外へ出たのかもしれないので）
double gt_turn(const GtMouse *m, double u);
#endif
