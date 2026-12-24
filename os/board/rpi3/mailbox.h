// メールボックスのプロパティインターフェース（チャンネル 8。ファームウェアに聞く・頼む）
#pragma once

#include <stddef.h>
#include <stdint.h>

// クロック ID（Mailbox-property-interface の Clocks 節）
#define MBOX_CLOCK_EMMC     1
#define MBOX_CLOCK_ARM      3
#define MBOX_CLOCK_CORE     4

// タグ（Mailbox-property-interface。GET_THROTTLED・SET_REBOOT_FLAGS・SET_SDHOST_CLOCK は Linux の
// include/soc/bcm2835/raspberrypi-firmware.h。ENABLE_QPU は raspberrypi/userland の hello_fft の mailbox.c）
#define MBOX_TAG_GET_ARM_MEMORY          0x00010005
#define MBOX_TAG_SET_POWER_STATE         0x00028001
#define MBOX_TAG_GET_CLOCK_RATE          0x00030002
#define MBOX_TAG_GET_VOLTAGE             0x00030003     // 値は µV。番号 1 = コア（ARM・VPU）
#define MBOX_TAG_GET_MAX_CLOCK_RATE      0x00030004
#define MBOX_TAG_GET_TEMPERATURE         0x00030006
#define MBOX_TAG_GET_MIN_CLOCK_RATE      0x00030007
#define MBOX_TAG_GET_MAX_TEMPERATURE     0x0003000A
#define MBOX_TAG_ENABLE_QPU              0x00030012
#define MBOX_TAG_GET_THROTTLED           0x00030046
#define MBOX_TAG_GET_CLOCK_RATE_MEASURED 0x00030047
#define MBOX_TAG_SET_CLOCK_RATE          0x00038002
#define MBOX_TAG_SET_SDHOST_CLOCK        0x00038042
#define MBOX_TAG_SET_REBOOT_FLAGS        0x00038064
#define MBOX_TAG_GET_CMDLINE             0x00050001
#define MBOX_VOLTAGE_CORE   1

// タグを 1 つ送る。value の words 語（64 まで）が要求の値で、成功（true）すると答えの値に書き換わる
bool mailbox_property(uint32_t tag, uint32_t *value, int words);
// 値を 1 つ渡して 1 つ受け取るタグ（id と応答の 2 語）。失敗すると false
bool mailbox_get_value(uint32_t tag, uint32_t id, uint32_t *value);

// クロック周波数（Hz）を得る。失敗すると 0
uint32_t mailbox_get_clock_rate(uint32_t clock_id);
// クロックを頼む。実際の値（Hz）を返す。0 は失敗。skip_turbo が false なら、ARM を最小より上にするとファームウェアが
// ターボ（電圧を上げる）にする（Linux の drivers/clk/bcm/clk-raspberrypi.c）
uint32_t mailbox_set_clock_rate(uint32_t clock_id, uint32_t hz, bool skip_turbo);

// SDHOST の SD のクロックを hz にしてもらう（出典: Linux の drivers/mmc/host/bcm2835.c の bcm2835_set_clock）。
// ファームウェアが分周（SDCDIV）を書き、コアのクロックが変わっても合わせ直す。成功なら実際のクロック（Hz）、
// 失敗（QEMU など、このタグがない）なら 0
uint32_t mailbox_set_sdhost_clock(uint32_t hz);

// 次の再起動の印（ビット 0 = tryboot: 次の 1 回だけ、config.txt の代わりに tryboot.txt を読む）。ファームウェアが
// 受け付けたら true。出典: Linux の drivers/firmware/raspberrypi.c（reboot "0 tryboot"）。Zero 2 W で効くことは
// 実機で確かめた（2026-11-16。資料に機種の一覧はない）
bool mailbox_set_reboot_flags(uint32_t flags);
// カーネルのコマンドライン（config.txt の cmdline= のファイルの中身）。読めなければ ""
void mailbox_get_cmdline(char *out, size_t size);

// 周辺機器の電源を入れて、入り終わるのを待つ。入らなければ false
bool mailbox_power_on(uint32_t device_id);

// ARM が使える RAM の範囲を得る
bool mailbox_get_arm_memory(uint32_t *base, uint32_t *size);
