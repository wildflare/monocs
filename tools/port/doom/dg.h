// DOOM の側（dg_doom.c）と端末の側（dg_term.c）が分け合うもの
#pragma once
#include <stdint.h>

// 端末の側
void dgt_show(const uint8_t *screen, const uint32_t palette[256]);  // 320×200 の番号の絵と色（0xBBGGRR）。端末が追いつかなければ出さない
void dgt_close(void);                   // 端末を元に戻す（何度呼んでもよい）
int dgt_key(int *pressed, unsigned char *key);
// マウス。前に聞いてからの動き（dx は向きを変える量、dy は歩く量（上が正）で、menu なら項目を選ぶ量）と、押しているボタン（1 左、2 右、4 中、8・16 ホイールの
// 上・下）。変わりがなければ false。1/35 秒ごとに聞く
int dgt_mouse(int menu, int *buttons, int *dx, int *dy);
void dgt_note(int volume, int note);    // 1/32 秒の音を送る（volume 0〜7、note 1〜25 が C5〜C7、0 は休み）
int dgt_tty(void);
extern int dgt_shown;                   // 出した絵の数
// DOOM の側
void dgd_quit(void);                    // Ctrl-C: 設定を保存して終わる
