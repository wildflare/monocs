// SD カードドライバ（SDHOST コントローラ、ポーリング、PIO）。2026-11-12 から SD カードはこちら
// 出典: SDHOST（0x7E202000）はペリフェラル資料に説明がない。レジスタの意味と手順は Linux の
//       drivers/mmc/host/bcm2835.c（raspberrypi/linux rpi-6.12.y）による（GPL のコードは写さず、レジスタと
//       手順の知識だけを使って書いた）。SD カードの手順は SD Physical Layer Simplified Specification
//       （4.2 節 初期化、4.7 節 コマンド）。ピンの割り当ては Zero 2 W のデバイスツリー（sdhost-gpio48）。
//
// SD カードは GPIO48〜53 を ALT0 にすると SDHOST につながる（ALT3 なら EMMC。EMMC は内蔵 Wi-Fi の SDIO に使う）。
// コマンド: SDARG に引数、SDCMD に番号と応答の種類と NEW を書き、NEW が消えたら終わり（FAIL ならエラー）。
// データ: SDHBCT（ブロックの大きさ）・SDHBLC（ブロックの数）を書いてから読み書きのコマンドを出し、SDEDM の
// FIFO の語数を見ながら SDDATA を 32 ビットずつ読み書きする。複数ブロックは最後に CMD12 で止める。
// 応答のあとカードがビジーになるコマンド（R1b: CMD7、CMD12）は、SDHSTS の BUSY を待つ。
// SD のクロック: SDCDIV = コアのクロック / SD のクロック - 2。コアのクロックはファームウェアが変えることがある
// （実機で 250MHz・400MHz を見た）ので、ファームウェアに合わせてもらう（mailbox_set_sdhost_clock）。
// QEMU にはそのタグがないので、そのときは自分で計算する。データモードの 3 ビットの分周では足りないので、
// SLOW_CARD でいつも 11 ビットの分周を使う（Linux と同じ）。
// ここはコマンドと読み書き・リセットの前の後始末。カードの準備（初期化・クロック・High Speed）は sd_card.c

#include <stdatomic.h>
#include "../../kernel/waitprof.h"
#include "../../kernel/klog.h"
#include "sdhost_int.h"
#include "board.h"
#include "cpu.h"
#include "le.h"
#include "mmio.h"
#include "timer.h"

#define READ_TRIES          4           // 読み出しは、失敗したらやり直す（sd_rw）
#define READ_RETRY_US       2000000     // ただし、始めてからこれだけたったら、もうやり直さない
#define MAX_BLOCKS_PER_CMD  0x1FF       // SDHBLC は 9 ビット

SdCard sdhost_card;
static struct sd_stats stats;
// 最後に失敗した転送の様子（記録用）
static struct {
    uint32_t hsts, edm, blc;            // SDHSTS・SDEDM・SDHBLC
    uint32_t block, words;              // 止まったブロックと、その残りの語数
    uint64_t us;                        // かかった時間
    uint32_t card;                      // 読み出しなら CMD13 で聞いたカードの状態（SD 仕様 4.10.1。ビット 12:9 が
                                        // 4 = 待ち、5 = 送っている、7 = 書いている）
} last_error;
static int pio_left;                    // sdhost_pio が途中でやめたときの残りの語数
static atomic_int busy_core;            // 読み書きの途中のコア + 1（0 = なし）
static atomic_bool settled;             // リセットの前に落ち着かせた（もう読み書きしない。sd_settle）

void sdhost_clear_errors(void)
{
    uint32_t hsts = mmio_read32(SDHSTS);
    if (hsts & SDHSTS_ERROR_MASK)
        mmio_write32(SDHSTS, hsts);
}

// 状態機械が読み書きの待ちで止まっていたら、データモードに戻す
void sdhost_kick_fsm(void)
{
    uint32_t edm = mmio_read32(SDEDM);
    uint32_t fsm = SDEDM_FSM(edm);
    if (fsm == FSM_READWAIT || fsm == FSM_WRITESTART1)
        mmio_write32(SDEDM, edm | SDEDM_FORCE_DATA_MODE);
}

static bool wait_not_new(uint64_t timeout_us, uint32_t *sdcmd)
{
    uint64_t end = timer_now_us() + timeout_us;
    uint32_t v;
    while ((v = mmio_read32(SDCMD)) & SDCMD_NEW) {
        if (timer_now_us() > end)
            return false;
    }
    if (sdcmd)
        *sdcmd = v;
    return true;
}

// コマンドを送る。resp は NULL 可（長い応答なら 4 語、短い応答なら resp[0]）。失敗すると false
bool sdhost_command(uint32_t index, uint32_t flags, uint32_t arg, uint32_t resp[4])
{
    if (!wait_not_new(100000, nullptr))
        return false;       // 前のコマンドが終わっていない
    sdhost_clear_errors();
    if (flags & R_BUSY)
        mmio_write32(SDHSTS, SDHSTS_BUSY);
    mmio_write32(SDARG, arg);
    mmio_write32(SDCMD, (index & 0x3F) | flags | SDCMD_NEW);

    uint32_t sdcmd;
    if (!wait_not_new(TIMEOUT_CMD_US, &sdcmd))
        return false;
    if (sdcmd & SDCMD_FAIL) {
        uint32_t hsts = mmio_read32(SDHSTS);
        mmio_write32(SDHSTS, SDHSTS_ERROR_MASK);
        // R3（ACMD41 の応答）には CRC がないので、CRC7 の誤りだけなら成功として扱う
        if (!(index == 41 && (hsts & SDHSTS_ERROR_MASK) == SDHSTS_CRC7_ERROR)) {
            sdhost_kick_fsm();
            return false;
        }
    }
    if (flags & R_BUSY) {
        uint64_t end = timer_now_us() + TIMEOUT_BUSY_US;
        while (!(mmio_read32(SDHSTS) & SDHSTS_BUSY)) {
            if (timer_now_us() > end)
                return false;
        }
        mmio_write32(SDHSTS, SDHSTS_BUSY);
    }
    if (resp) {
        resp[0] = mmio_read32(SDRSP0);
        if (flags & R_LONG)
            for (int i = 1; i < 4; i++)
                resp[i] = mmio_read32(SDRSP0 + 4 * i);
    }
    return true;
}

// bytes バイト（1 ブロック）を FIFO とやりとりする。buf は 4 バイト境界でなくてもよい
// 読み出しは、FIFO に FIFO_BURST 語（残りがそれより少なければ残り全部）たまるまで待ってから読む（Linux の
// bcm2835_transfer_block_pio と同じ。SDEDM の語数は SD のクロックで数えるので、ARM から速く読むと少し遅れる）
bool sdhost_pio(bool write, uint8_t *buf, int bytes)
{
    int words = bytes / 4;
    uint64_t end = timer_now_us() + TIMEOUT_DATA_US;
    while (words > 0) {
        uint32_t edm = mmio_read32(SDEDM);
        int avail = write ? FIFO_WORDS - (int)SDEDM_FIFO_WORDS(edm) : (int)SDEDM_FIFO_WORDS(edm);
        int burst = words < FIFO_BURST ? words : FIFO_BURST;
        if (avail < burst) {
            if ((mmio_read32(SDHSTS) & SDHSTS_ERROR_MASK) || timer_now_us() > end) {
                pio_left = words;
                return false;
            }
            continue;
        }
        if (avail > words)
            avail = words;
        words -= avail;
        for (; avail > 0; avail--, buf += 4) {
            if (write)
                mmio_write32(SDDATA, le32_get(buf));
            else
                le32_put(buf, mmio_read32(SDDATA));
        }
    }
    return true;
}

// 書き込みで、1 ブロックがカードに送り終わるのを待つ（Linux も PIO の書き込みでは、次のブロックを
// SDHSTS_BLOCK の後に渡す）。待たないと、複数ブロックの書き込みの最後のブロックを送り終わる前に CMD12 を
// 出して、そのブロックが書かれない（2026-11-13、実機の sdtest で再現。これで FAT を壊した）。最後のブロック
// だけ待つのでもだめ（前のブロックの SDHSTS_BLOCK が残っているので、すぐ抜ける）
static bool wait_block(void)
{
    uint64_t end = timer_now_us() + TIMEOUT_BUSY_US;
    while (!(mmio_read32(SDHSTS) & SDHSTS_BLOCK)) {
        if ((mmio_read32(SDHSTS) & SDHSTS_ERROR_MASK) || timer_now_us() > end)
            return false;
    }
    mmio_write32(SDHSTS, SDHSTS_BLOCK);
    return true;
}

// 読み出しの後に FIFO に残った語を捨てる（複数ブロックの読み出しでは、CMD12 が届くまでにカードが次の
// ブロックを送り始める）。残したままだと、次の読み出しの先頭に入って中身が 4 バイト単位でずれる
void sdhost_drain_fifo(void)
{
    for (int i = 0; i < 4 * FIFO_WORDS; i++) {
        if (!SDEDM_FIFO_WORDS(mmio_read32(SDEDM))) {
            timer_delay_us(1);   // 遅れて数えられた語がないか、もう一度見る
            if (!SDEDM_FIFO_WORDS(mmio_read32(SDEDM)))
                return;
        }
        (void)mmio_read32(SDDATA);
    }
}

// 読み書きの後、状態機械が次のコマンドを受けられるようになるのを待つ（書き込みならカードのビジーの間も）
bool sdhost_wait_idle(bool write)
{
    uint32_t alternate = write ? FSM_WRITESTART1 : FSM_READWAIT;
    uint64_t end = timer_now_us() + TIMEOUT_BUSY_US;
    for (;;) {
        uint32_t edm = mmio_read32(SDEDM);
        uint32_t fsm = SDEDM_FSM(edm);
        if (fsm == FSM_IDENTMODE || fsm == FSM_DATAMODE)
            return true;
        if (fsm == alternate) {
            mmio_write32(SDEDM, edm | SDEDM_FORCE_DATA_MODE);
            return true;
        }
        if (timer_now_us() > end)
            return false;
    }
}

// 1 回の転送の中身（コマンド → ブロックごとにやりとり → 止める）。*done はやりとりしたブロックの数
static bool transfer_blocks(bool write, uint32_t sector, uint32_t count, uint8_t *buf, uint32_t *done)
{
    uint32_t index = write ? (count > 1 ? 25 : 24) : (count > 1 ? 18 : 17);
    uint32_t addr = sdhost_card.high_capacity ? sector : sector * SD_SECTOR_SIZE;

    uint64_t t0 = timer_now_us();
    if (!write)
        sdhost_drain_fifo();
    mmio_write32(SDHSTS, SDHSTS_BLOCK);
    mmio_write32(SDHBCT, SD_SECTOR_SIZE);
    mmio_write32(SDHBLC, count);
    if (!sdhost_command(index, R_SHORT | (write ? SDCMD_WRITE : SDCMD_READ), addr, nullptr))
        return false;
    uint64_t t1 = timer_now_us();
    stats.cmd_us += t1 - t0;

    for (; *done < count; ++*done, buf += SD_SECTOR_SIZE)
        if (!sdhost_pio(write, buf, SD_SECTOR_SIZE) || (write && !wait_block()))
            return false;
    uint64_t t2 = timer_now_us();
    stats.pio_us += t2 - t1;

    if (count > 1 && !sdhost_command(12, R_BUSY, 0, nullptr))   // 複数ブロック: 止める（書き込みならビジーも待つ）
        return false;
    if (!sdhost_wait_idle(write))
        return false;
    if (!write)
        sdhost_drain_fifo();
    if (mmio_read32(SDHSTS) & SDHSTS_ERROR_MASK)
        return false;
    stats.done_us += timer_now_us() - t2;
    return true;
}

// 失敗した転送の様子を記録し、次のコマンドを受けられるように後始末する
static void recover(bool write, uint32_t count, uint32_t done, uint64_t us)
{
    last_error.hsts = mmio_read32(SDHSTS);
    last_error.edm = mmio_read32(SDEDM);
    last_error.blc = mmio_read32(SDHBLC);
    last_error.block = done;
    last_error.words = (uint32_t)pio_left;
    last_error.us = us;
    last_error.card = 0;
    sdhost_clear_errors();
    sdhost_kick_fsm();
    if (!write) {
        uint32_t st[4];
        last_error.card = sdhost_command(13, R_SHORT, sdhost_card.rca, st) ? st[0] : 0xFFFFFFFF;
    }
    if (count > 1)
        sdhost_command(12, R_BUSY, 0, nullptr);
    sdhost_wait_idle(write);
    sdhost_drain_fifo();
    sdhost_clear_errors();
}

// 読み出しにかかった時間の数え上げ（mem の slowest read）
static void note_read_time(uint64_t us)
{
    if (us > stats.read_max_us)
        stats.read_max_us = us;
    if (us > 10000)
        stats.read_slow[us > 250000 ? 3 : us > 100000 ? 2 : us > 50000 ? 1 : 0]++;
}

static bool transfer1(bool write, uint32_t sector, uint32_t count, uint8_t *buf)
{
    uint64_t t0 = timer_now_us();
    uint32_t done = 0;
    pio_left = 0;
    bool ok = transfer_blocks(write, sector, count, buf, &done);
    uint64_t us = timer_now_us() - t0;
    if (!ok)
        recover(write, count, done, us);
    else if (!write)
        note_read_time(us);
    return ok;
}

static bool transfer(bool write, uint32_t sector, uint32_t count, uint8_t *buf)
{
    // 印を立ててから settled を見る（sd_settle は逆の順）ので、どちらかが必ず相手に気づく
    atomic_store(&busy_core, cpu_id() + 1);
    bool ok = !atomic_load(&settled) && transfer1(write, sector, count, buf);
    atomic_store(&busy_core, 0);
    return ok;
}

// リセットの前に、カードを落ち着かせる（2026-12-24。power.c の board_reset_soon から。この後は読み書きできない）。
// カードがデータを受けて中で書いている間（DAT0 が Low。中の整理で 0.1 秒を超えることがある）にリセットすると、
// カードの電源は切れないので、SoC の ROM が bootcode.bin を読めず、USB からの起動を待ったまま起動しない
// （実機で 5 回のうち 2 回。先に落ち着かせれば 5 回とも起動。tools/test/power/rststate.sh）。
// 割り込みの中・例外の後・ほかのコアの読み書きの途中でも呼べる
void sd_settle(void)
{
    if (!sdhost_card.ready || atomic_exchange(&settled, true))
        return;
    int c;
    uint64_t end = timer_now_us() + 1000000;    // ほかのコアの 1 回の転送が終わるのを待つ（次は始まらない）
    while ((c = atomic_load(&busy_core)) && c != cpu_id() + 1 && timer_now_us() < end)
        ;
    mmio_write32(SDEDM, mmio_read32(SDEDM) | SDEDM_FORCE_DATA_MODE);    // 途中で止まった読み書きから出る
    sdhost_command(12, R_BUSY, 0, nullptr);            // 複数ブロックの途中なら止める（途中でなければ、カードは答えない）
    end = timer_now_us() + TIMEOUT_BUSY_US;
    while (board_watchdog_usable() && !(mmio_read32(GPLEV1) & (1U << (50 - 32))) && timer_now_us() < end)
        ;                                       // DAT0（GPIO50）が High になるまで（QEMU はこのピンを真似ない）
    sdhost_command(0, R_NONE, 0, nullptr);
}

void sd_get_stats(struct sd_stats *st)
{
    *st = stats;
}

// 1 回のコマンドで読み書きする。読み出しは、失敗したら何回かやり直す（Linux と同じ。2026-12-23）: カードの中のデータが
// 訂正できない所を読むと、データが来ないまま 0.5 秒（SDTOUT・TIMEOUT_DATA_US）たつ（card のビット 21、CARD_ECC_FAILED。
// ふだんの 1 回は 5ms 未満）。書き込みはやり直さない（どこまで書けたかわからない）。やり直しの間も VFS のロックを
// 持っているので、長くは続けない
static bool transfer_retry(bool write, uint32_t sector, uint32_t count, uint8_t *p)
{
    uint64_t start = timer_now_us();
    for (int t = 1;; t++) {
        if (transfer(write, sector, count, p))
            return true;
        if (atomic_load(&settled))
            return false;
        if (write)
            stats.write_errors++;
        else
            stats.read_errors++;
        klog_printf("sd: %s error at sector %u (%u sectors), try %d (hsts 0x%x, edm 0x%x, blc %u; block %u, "
                    "%u words left, %llu us; card 0x%x)", write ? "write" : "read", (unsigned)sector, (unsigned)count, t,
                    (unsigned)last_error.hsts, (unsigned)last_error.edm, (unsigned)last_error.blc, (unsigned)last_error.block,
                    (unsigned)last_error.words, (unsigned long long)last_error.us, (unsigned)last_error.card);
        if (write || t == READ_TRIES || timer_now_us() - start >= READ_RETRY_US)
            return false;
    }
}

static bool sd_rw(bool write, uint32_t sector, uint32_t count, uint8_t *p)
{
    if (!sdhost_card.ready)
        return false;
    uint64_t t0 = timer_now_us(), c0 = timer_count();
    if (write) {
        stats.writes++;
        stats.write_sectors += count;
    } else {
        stats.reads++;
        stats.read_sectors += count;
    }
    while (count > 0) {
        uint32_t n = count > MAX_BLOCKS_PER_CMD ? MAX_BLOCKS_PER_CMD : count;
        if (!transfer_retry(write, sector, n, p))
            return false;
        sector += n;
        count -= n;
        p += n * SD_SECTOR_SIZE;
    }
    if (write)
        stats.write_us += timer_now_us() - t0;
    else
        stats.read_us += timer_now_us() - t0;
    waitprof_note(write ? WAIT_SD_WRITE : WAIT_SD_READ, nullptr, c0, timer_count());
    return true;
}

bool sd_read(uint32_t sector, uint32_t count, void *buf)
{
    return sd_rw(false, sector, count, buf);
}

bool sd_write(uint32_t sector, uint32_t count, const void *buf)
{
    return sd_rw(true, sector, count, (uint8_t *)buf);   // 書き込みではバッファを読むだけ
}
