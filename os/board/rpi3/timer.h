// ARM 汎用タイマー（システムティック）
#pragma once

#include <stdint.h>

#define TIMER_HZ    100

void timer_init(void);
void timer_handle_irq(void);
uint64_t timer_ticks(void);
uint64_t timer_freq(void);
uint64_t timer_count(void);     // 細かい時計（CNTPCT_EL0。timer_freq() 回で 1 秒）

// 起動からの経過時間（マイクロ秒）。割り込みなしでも使える
uint64_t timer_now_us(void);
void timer_delay_us(uint64_t us);
// コア 0 を次の割り込みまで眠らせる（省電力。コア 1〜3 では何もしない）
void cpu_idle(void);
// 待つ間に眠る（どのコアでも）: コア 0 は cpu_idle、コア 1〜3（pthread のスレッド）はイベントストリームと wfe
// （約 0.85ms か sev まで）。select・poll・epoll・ソケット・pipe の待ち（2026-12-04）
void cpu_wait(void);
uint64_t timer_idle_us(void);           // コア 0 が眠っていた時間の合計
void cpu_wake_waiters(void);            // 待っているコアを全部（コア 0 も）起こす
void cpu_idle_account(uint64_t ticks);  // wfe などで眠った時間（CNTPCT の数）を、このコアの眠っていた時間に足す
// 時計の値 end（timer_count）まで、このコアを眠らせて待つ（10ms より短い待ち用。どのコアでも）。遅れは回って待つのと同じ
void cpu_sleep_until(uint64_t end);
void cpu_event_stream(bool on);         // このコアの wfe を約 0.85ms ごとに起こす（タイマーのイベントストリーム）
