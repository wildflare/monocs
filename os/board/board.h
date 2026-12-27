// 基板（Raspberry Pi Zero 2 W・BCM2837）に頼むことの一覧（2026-12-17。docs/board.md）。
// kernel・fs・net・libc・slimcc・api は、周辺機器の番地・mmio・メールボックスを直接使わず、ここの関数と、
// 基板のドライバの見出し（uart.h・timer.h・irq.h・sd.h・usb.h・wifi.h・led.h など。名前は今のまま）を使う。
// 中身は os/board/rpi3/。別の基板に移すときは、os/board/<基板>/ にここと同じ名前の関数を用意する
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// ---- メモリの配置（恒等マップ。os/arch/aarch64/mmu.c）----
#define BOARD_RAM_END       0x20000000UL    // RAM の終わり（512MB。ここまでを Normal でマップする）
#define BOARD_DEVICE_START  0x3F000000UL    // 周辺機器（Device）
#define BOARD_LOCAL_START   0x40000000UL    // ARM ローカル周辺（Device）
#define BOARD_CORES         4

// ---- コア（os/board/rpi3/cores.c）----
// ほかのコア（1〜）を entry から動かし始める（ファームウェアのスピンテーブル）
void board_cores_release(const void *entry);
// このコアで、ほかのコアからの知らせとこのコアのタイマーの割り込みを受ける
void board_core_irq_init(int core);
// core に知らせ（ビットの組）を送る。受けた側は割り込みで board_ipi_take
void board_ipi_send(int core, uint32_t bits);
uint32_t board_ipi_take(int core);
void board_wake_core0(void);    // cpu_idle で眠っているコア 0 を割り込みで起こす（ほかのコアから）
// コア 0 に FIQ を送る（割り込みを止めていても届く。固まった所を調べる: os/kernel/watchdog.c）。taken は受けた側で
void board_probe_core0(void);
void board_probe_taken(void);
// このコアの割り込みの要因
enum { BOARD_IRQ_IPI = 1, BOARD_IRQ_PMU = 2, BOARD_IRQ_TIMER = 4, BOARD_IRQ_DEVICE = 8 };
unsigned board_core_irq_source(int core);
void board_device_irq(void);    // BOARD_IRQ_DEVICE（USB・UART など）を、コア 0 のほかのコアで受けたとき

// ---- 電源・ウォッチドッグ（os/board/rpi3/power.c）----
bool board_watchdog_usable(void);   // 使えるか（QEMU は使わない）
void board_watchdog_start(void);    // 約 16 秒で切れるように入れる
void board_watchdog_feed(void);
void board_watchdog_stop(void);
// すぐリセットする（先に SD カードの書き込みの終わりを待つ。ふつうは数 ms、長くて数秒）。halt なら、ファームウェアが止まったまま待つ（電源を入れ直すまで起動しない）
void board_reset_soon(bool halt);

// ---- 情報（os/board/rpi3/info.c）----
bool board_ram(uint64_t *base, uint64_t *size);     // ARM が使える RAM
void board_cmdline(char *buf, size_t size);         // ファームウェアが渡したコマンドライン（なければ空）
bool board_trial_boot_next(void);                   // 次の 1 回だけ試しの起動（Raspberry Pi の tryboot）
// 温度（千分の 1 度）・ARM のクロック（Hz）・電源の不足などの印。わからないものは 0
void board_sensors(int32_t *temp_mc, uint32_t *arm_hz, uint32_t *throttled);

// ---- この基板だけのコマンド（os/board/rpi3/cmds.c。os/kernel/kcmd.c の表から）----
int board_cmd_clock(int argc, char **argv);     // clock: クロック・温度・電圧
void board_hang_with_irqs_off(int sec);             // watchdog test hang
