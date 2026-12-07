// 割り込みの振り分け（ARM ローカル割り込みコントローラ）
#pragma once

void irq_init(void);
void irq_dispatch(void);
void irq_wake_core0(void);  // ほかのコアから、コア 0 を割り込みで起こす
unsigned long irq_spurious(void);   // 要因のなかった割り込みの数
