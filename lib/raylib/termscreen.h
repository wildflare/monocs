// 端末を、絵の出る 1 枚の画面として使う（raylib の端末用の差し込み口 rcore_terminal.c が使う。Linux でも同じソースで動く）
#ifndef TERMSCREEN_H
#define TERMSCREEN_H
#include <stdbool.h>
#include <stdint.h>

typedef enum { TERM_KEY, TERM_KEY_UP, TERM_MOVE, TERM_DOWN, TERM_UP, TERM_WHEEL, TERM_RESIZE, TERM_QUIT } TermType;

typedef struct {
    TermType type;
    int key;                // TERM_KEY: raylib のキーの番号（0 は対応するキーなし）。TERM_DOWN・TERM_UP: ボタン（0 左、1 右、2 中）
    int ch;                 // TERM_KEY: 文字（Unicode。0 は文字でないキー）
    bool shift, ctrl, alt;  // TERM_KEY: 一緒に押している（Shift なども別に届く端末では、いつも false）
    bool exact;             // TERM_KEY: 放したら TERM_KEY_UP が届く
    float x, y;             // マウスの位置（絵の点で）。TERM_WHEEL は回した向き
} TermEvent;

bool term_open(void);                       // 画面を絵のために切り替える。端末でなければ false
void term_close(void);                      // 元に戻す（何度呼んでもよい。プログラムの終わりにも自動で）
void term_size(int *w, int *h);             // 縮めずに出せる、いちばん大きな絵
bool term_ready(void);                      // 前の絵を端末が描き終えた
// 絵を出す（変わった所だけ送る。大きすぎれば縮める）。rgba は下の行から。rows は、前に出してから描かれた所の印
// （rgba の行ごとに、1 ビットが横 1 << shift 点）で、ここにない所は前と同じとみなす
void term_show(const uint32_t *rgba, int w, int h, const uint64_t *rows, int shift);
void term_wait(int ms);                     // 端末から何か届くまで待つ
bool term_event(TermEvent *e);              // 届いたキー・マウスを 1 つずつ。なければ false
void term_unget(const TermEvent *e);        // 最後に取ったものを 1 つ戻す
#endif
