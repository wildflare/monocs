// DOOM の側（dg_doom.c）と端末の側（dg_term.c）が分け合うもの
#pragma once
#include <stdint.h>

// 端末の側
void dgt_show(const uint8_t *screen, const uint32_t palette[256]);  // 320×200 の番号の絵と色（0xBBGGRR）。端末が追いつかなければ出さない
int dgt_key(int *pressed, unsigned char *key);
// マウス。前に聞いてからの動き（dx は向きを変える量、dy は歩く量（上が正）で、menu なら項目を選ぶ量）と、押しているボタン（1 左、2 右、4 中、8・16 ホイールの
// 上・下）。変わりがなければ false。1/35 秒ごとに聞く
// relative なら動かした分だけ向きを変える。でなければ、矢印の場所を狙い（dgt_aim）、端のほうにあるときだけ向きを変える。strafe は、右ボタンが横歩き
int dgt_mouse(int menu, int relative, int strafe, int *buttons, int *dx, int *dy);
double dgt_aim(void);                   // 矢印の場所の、絵の真ん中からのずれ（-1〜1）
// DOOM の側
void dgd_quit(void);                    // Ctrl-C: 設定を保存して終わる
