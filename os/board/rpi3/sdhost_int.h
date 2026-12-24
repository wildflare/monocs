// SDHOST のドライバ（sdhost.c・sd_card.c）の中だけの宣言: レジスタと、コマンドを出す関数。出典は sdhost.c の頭

#pragma once
#include <stdint.h>
#include "bcm2837.h"
#include "sd.h"

#define SDHOST_BASE     (PERIPHERAL_BASE + 0x202000)
#define SDCMD           (SDHOST_BASE + 0x00)    // コマンド
#define SDARG           (SDHOST_BASE + 0x04)    // 引数
#define SDTOUT          (SDHOST_BASE + 0x08)    // タイムアウトの数（SD のクロックの数）
#define SDCDIV          (SDHOST_BASE + 0x0C)    // クロックの分周（値 + 2 で割る）
#define SDRSP0          (SDHOST_BASE + 0x10)    // 応答（31:0）。長い応答は SDRSP0〜3
#define SDHSTS          (SDHOST_BASE + 0x20)    // 状態（1 を書いて消す）
#define SDVDD           (SDHOST_BASE + 0x30)    // カードの電源
#define SDEDM           (SDHOST_BASE + 0x34)    // 状態機械と FIFO の語数（Emergency Debug Mode）
#define SDHCFG          (SDHOST_BASE + 0x38)    // 設定
#define SDHBCT          (SDHOST_BASE + 0x3C)    // ブロックの大きさ（バイト）
#define SDDATA          (SDHOST_BASE + 0x40)    // データ
#define SDHBLC          (SDHOST_BASE + 0x50)    // ブロックの数

#define SDCMD_NEW           0x8000
#define SDCMD_FAIL          0x4000
#define SDCMD_BUSYWAIT      0x0800
#define SDCMD_NO_RESPONSE   0x0400
#define SDCMD_LONG_RESPONSE 0x0200
#define SDCMD_WRITE         0x0080
#define SDCMD_READ          0x0040

#define SDHSTS_BUSY         0x0400
#define SDHSTS_BLOCK        0x0200      // 1 ブロックの転送が終わった（書き込みはカードに書けたところまで）
#define SDHSTS_REW_TIMEOUT  0x0080
#define SDHSTS_CMD_TIMEOUT  0x0040
#define SDHSTS_CRC16_ERROR  0x0020
#define SDHSTS_CRC7_ERROR   0x0010
#define SDHSTS_FIFO_ERROR   0x0008
#define SDHSTS_ERROR_MASK   (SDHSTS_CMD_TIMEOUT | SDHSTS_REW_TIMEOUT | SDHSTS_CRC16_ERROR | SDHSTS_CRC7_ERROR | \
                             SDHSTS_FIFO_ERROR)
#define SDHSTS_CLEAR_ALL    0x7F8

#define SDHCFG_BUSY_IRPT_EN (1U << 10)  // ビジーの終わりを SDHSTS_BUSY に出す（割り込みは使わない）
#define SDHCFG_BLOCK_IRPT_EN (1U << 8)  // ブロックの終わりを SDHSTS_BLOCK に出す（割り込みは使わない）
#define SDHCFG_SLOW_CARD    (1U << 3)
#define SDHCFG_WIDE_EXT_BUS (1U << 2)   // 4 ビットのバス
#define SDHCFG_WIDE_INT_BUS (1U << 1)

#define SDEDM_FORCE_DATA_MODE   (1U << 19)
#define SDEDM_WRITE_THRESHOLD_SHIFT 9
#define SDEDM_READ_THRESHOLD_SHIFT  14
#define SDEDM_THRESHOLD_MASK    0x1F
#define SDEDM_FIFO_WORDS(edm)   (((edm) >> 4) & 0x1F)
#define SDEDM_FSM(edm)          ((edm) & 0xF)
#define FSM_IDENTMODE           0x0
#define FSM_DATAMODE            0x1
#define FSM_READWAIT            0x4
#define FSM_WRITESTART1         0xA

#define FIFO_WORDS          16
#define FIFO_THRESHOLD      4       // シリコンのバグのため、FIFO の閾値を小さくする（Linux と同じ）
#define FIFO_BURST          8       // 読むのは FIFO にこれだけ（残りが少なければ残り全部）たまってから（Linux と同じ）

// コマンドの番号と応答の種類（SD 仕様 4.7）
#define R_NONE      SDCMD_NO_RESPONSE
#define R_SHORT     0                           // R1、R3、R6、R7
#define R_LONG      SDCMD_LONG_RESPONSE         // R2
#define R_BUSY      SDCMD_BUSYWAIT              // R1b

#define TIMEOUT_CMD_US      1000000
#define TIMEOUT_BUSY_US     2000000     // 書き込みの後のビジー（カードによっては長い）
#define TIMEOUT_DATA_US     500000      // 1 ブロックの FIFO の待ち

typedef struct {
    bool ready;             // 準備ができた（読み書きしてよい）
    bool high_capacity;     // SDHC・SDXC（番地がセクタの番号。違えばバイト）
    uint32_t rca;           // カードの番号（CMD3 の答え。上の 16 ビット）
} SdCard;
extern SdCard sdhost_card;

// コマンドを送る。resp は NULL 可（長い応答なら 4 語、短い応答なら resp[0]）。失敗すると false
bool sdhost_command(uint32_t index, uint32_t flags, uint32_t arg, uint32_t resp[4]);
bool sdhost_pio(bool write, uint8_t *buf, int bytes);   // FIFO とやりとりする
bool sdhost_wait_idle(bool write);      // 次のコマンドを受けられるようになるのを待つ
void sdhost_drain_fifo(void);           // FIFO に残った語を捨てる
void sdhost_clear_errors(void);
void sdhost_kick_fsm(void);             // 状態機械が読み書きの待ちで止まっていたら、データモードに戻す
