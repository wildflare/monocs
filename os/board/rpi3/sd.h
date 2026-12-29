// SD カード（SDHOST コントローラ。ポーリング、PIO。os/board/rpi3/sdhost.c）。2026-12-15 に、SDHOST が使えないときの
// 予備の EMMC のドライバ（sd_emmc.c）と、その上で SDHOST を試す sdtest（sd_test.c）を消した（docs/simplify.md の B2。
// git の履歴にある。SDHOST のドライバを直すときは、それを戻して確かめる）
#pragma once

#include <stdint.h>

#define SD_SECTOR_SIZE  512

bool sd_init(void);
bool sd_read(uint32_t sector, uint32_t count, void *buf);
bool sd_write(uint32_t sector, uint32_t count, const void *buf);
// カードを待たない書き込み（count は SD_START_MAX まで。1 つずつ）: 始めてから、sd_write_poll を 0 でなくなるまで呼ぶ
// （0: 途中、1: 書けた、-1: 失敗。終わりは 1 回だけ返す）。それまで buf を変えない。途中でほかのコアが読み書きすると、
// そのコアが先にこれを終わらせる
#define SD_START_MAX    0x1FF
bool sd_write_start(uint32_t sector, uint32_t count, const void *buf);
int sd_write_poll(void);

// 読み書きの回数（コマンド）・セクタ数・かかった時間（シェルの mem で表示する）
struct sd_stats {
    uint64_t reads, read_sectors, read_us;
    uint64_t writes, write_sectors, write_us;
    // 内訳（読み書きの合計）: コマンドを出して応答が来るまで、ブロックの準備を待つ間、
    // DATA レジスタとの受け渡し（PIO）、最後のブロックの後に転送の完了を待つ間
    uint64_t cmd_us, ready_us, pio_us, done_us;
    uint64_t read_errors, write_errors;
    uint32_t read_slow[4];      // 読み出しのコマンド 1 回が 10・50・100・250ms を超えた数（それぞれ、上の区分は含まない）
    uint64_t read_max_us;       // うまくいった読み出しの、いちばん長かった 1 回
};
void sd_get_stats(struct sd_stats *st);
void sd_settle(void);               // リセットの前に、カードの書き込みの終わりを待つ（この後は読み書きできない）

uint32_t sd_clock_hz(void);         // 今の SD のクロック（使えなければ 0）
