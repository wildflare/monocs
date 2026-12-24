// GPIO のピンの設定（カーネルのドライバが使う分。アプリ用は lib/gpio）
// 出典: BCM2835 ARM Peripherals 6 章（6.1 の GPFSELn・GPPUD・GPPUDCLKn、6.2 の機能の表）
#pragma once

#include <stdint.h>
#include "bcm2837.h"
#include "mmio.h"

// 機能（GPFSELn の 3 ビットの値）
#define PIN_OUTPUT      1U
#define PIN_ALT0        4U
#define PIN_ALT3        7U

// プル（GPPUD の値）
#define PIN_PULL_OFF    0U
#define PIN_PULL_UP     2U

// ピン 1 本の機能を選ぶ（10 本ずつのレジスタに 3 ビットずつ）
static inline void pin_function(int pin, uint32_t fn)
{
    uintptr_t reg = GPFSEL0 + (uintptr_t)(pin / 10) * 4;
    int shift = pin % 10 * 3;
    mmio_write32(reg, (mmio_read32(reg) & ~(7U << shift)) | fn << shift);
}

// first から count 本（GPIO0〜31 か 32〜53 の片方の中）のプルを決める。GPPUD に書く → 150 サイクル待つ →
// GPPUDCLK に当てるピン → 150 サイクル待つ → 両方 0 に（6.1 節の手順）
static inline void pin_pull(int first, int count, uint32_t pull)
{
    uintptr_t clk = first < 32 ? GPPUDCLK0 : GPPUDCLK1;
    mmio_write32(GPPUD, pull);
    delay_cycles(150);
    mmio_write32(clk, ((1U << count) - 1) << (first % 32));
    delay_cycles(150);
    mmio_write32(GPPUD, 0);
    mmio_write32(clk, 0);
}
