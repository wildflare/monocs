// GPU（VideoCore IV の QPU）で計算する（os/kernel/qpu.c。2026-12-03、試しの段階）
#pragma once

#include <stdbool.h>
#include <stdint.h>

bool qpu_enable(bool on);      // メールボックスで QPU の電源を入れる・切る
int qpu_selftest(int nqpu);    // 試しのプログラムを nqpu 個の QPU で動かす（シェルの qputest）

// アプリ・サービスから（OS の関数 monocs_qpu_open・close・execute。Zero 2 W のための関数で、約束の外）
int qpu_open(void);             // 電源を入れて持ち主になる。QPU の数（12）。使われていれば -1（EBUSY）
void qpu_close(void);
void qpu_close_owner(int owner);   // 持ち主が終わったとき（os/slimcc/run.c・os/kernel/svc.c）
// nqpu 個の QPU で code（バスアドレス）を動かし、全部が終わるまで待つ。unifs[q] は q 番目のユニフォームのバスアドレス。
// 0、時間切れは -1（ETIMEDOUT）
int qpu_execute(uint32_t code, const uint32_t *unifs, int nqpu, int timeout_ms);
