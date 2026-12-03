// GPU（VideoCore IV の QPU）で計算する（os/kernel/qpu.c。2026-12-03、試しの段階）
#pragma once

#include <stdbool.h>

bool qpu_enable(bool on);      // メールボックスで QPU の電源を入れる・切る
int qpu_selftest(int nqpu);    // 試しのプログラムを nqpu 個の QPU で動かす（シェルの qputest）
