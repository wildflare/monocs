// アプリとシェルの「端末」の相手（os/kernel/ttydev.c）: ふだんはコンソール、`ssh -t HOST コマンド` の行の間はその ssh
#pragma once

#include <stdbool.h>
#include <stddef.h>

bool ttydev_has_input(void);
char ttydev_getc(void);         // 1 文字（届くまで待つ）
void ttydev_wait_input(void);   // 次の割り込み（文字・タイマー）まで眠る。シグナルの関数もここで呼ばれる
void ttydev_write(const char *s, size_t n);
