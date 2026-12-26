// 割り込みの振り分け（ARM ローカル割り込みコントローラ）
#pragma once

void irq_init(void);
void irq_dispatch(void);
void irq_wake_core0(void);  // ほかのコアから、コア 0 を割り込みで起こす
void irq_route_devices(int core);   // USB・UART・EMMC の割り込みを受けるコアを選ぶ（0 かサービスのコア）
int irq_device_core(void);          // 今、受けるコア
unsigned long irq_device_count(void);   // コア 0 のほかで受けた数
unsigned long irq_spurious(void);   // 要因のなかった割り込みの数
