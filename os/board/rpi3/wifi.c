// 内蔵 Wi-Fi（CYW43436 = BCM43430 系、SDIO）のドライバ: チップの初期化とファームウェアの読み込み、
// 制御のコマンド（SDPCM・BCDC）、イベント、スキャン、接続、データの送受信。
// つなぐ手順（設定ファイル、自動の接続）は wifi_auto.c、SDIO のバスは sdio.c、lwIP とのつなぎは os/net/net.c
// 出典: Linux drivers/net/wireless/broadcom/brcm80211/brcmfmac（sdio.c・bcmsdh.c・chip.c、ISC ライセンス。
//       rpi-6.12.y）のレジスタと手順。コードは写さず、手順を見て書いた
//
// チップの中は「バックプレーン」（32 ビットの番地の空間）で、SDIO の機能 1 から 32KB の窓を通して読み書きする。
// 窓の位置は機能 1 の SBADDRLOW・MID・HIGH（番地の 15〜31 ビット）、窓の中は機能 1 の番地 0x8000 から
// （4 バイトの読み書きは SBSDIO_SB_ACCESS_2_4B_FLAG を立てる）。

#include <string.h>
#include "wifi.h"
#include "sdio.h"
#include "timer.h"
#include "irq.h"
#include "../../kernel/klog.h"
#include "../../kernel/smp.h"
#include "../../kernel/svc.h"
#include "wifi_int.h"

// 受信の仕事をサービスのコア（コア 3）でする（2026-12-03。ユーザーと合意）。コア 0 はアプリの main と割り込みを
// 受け持つので、チップからの読み出し（SDIO）と lwIP の処理を割り込みの中でしていると、通信が多いときに main が
// 数 ms 止まった（tools/timing/latency.c で、Pi 5 から scp で送り続けると最大 7.6ms）。offload の間は:
//   - EMMC の割り込みはコア 0 に送らない（割り込みコントローラで止めたまま）。サービスのコアが回るたびに
//     コントローラの CARD の印を見て気づく（2026-12-10、ユーザーと合意（案 A））。前はコア 0 の割り込みが EMMC を
//     止めて rx_kick を立てていたが、コア 0 が受け始めたところでサービスのコアがバスを取って線を下げると、要因の
//     ない割り込み（irq.c の source 0）になった（実機で、起きた 5 回とも、コア 3 が下げてから 1µs 以内）。
//     気づくのは、サービスのコアが起きたとき（タイマーのイベントストリームで約 0.85ms ごと、コア 0 の割り込みの
//     sev）なので、受信に気づくのが最大 約 0.85ms 遅れうる
//   - コア 0 の 10ms ごとのタイマー（wifi_net_poll）は何もしない
//   - lwIP からの送信（wifi_send_eth）は待ち行列に入れて sev するだけ（コア 0 の割り込みの中の TCP の再送などで
//     SDIO を使わないように）。ほかのコアのシェルのコマンド（wifi_ioctl など）は今までどおり自分で使う
//   - サービスのコアが、CARD の印・rx_kick（offload に切り替わる前に届いた割り込み）・10ms ごと・送る待ちが
//     あるときに読み・送る
// サービスがない（コア 3 がアプリに渡されている）ときは、今までどおりコア 0 でする
static atomic_bool offload;
static atomic_bool service_core_on;         // サービスのコアが回っている
static atomic_bool app_on;                  // コア 0 でアプリが動いている（いちばん外側。os/slimcc/run.c）
static atomic_bool rx_kick;
static uint64_t core_next_poll;     // 次に、知らせがなくても読みに行く時刻（timer_count）
void (*wifi_rx_hook)(const uint8_t *frame, uint32_t len);

// ---- データ（チャンネル 2）。lwIP の送信は待てない（割り込みの中のこともある）ので、待ち行列に入れて、バスが
// 空いていればすぐ送る。届いたフレームは wifi_rx_hook（os/net/net.c）へ ----
#define TXQ_LEN 128     // 32 では、小さな TCP の切れ端が続くとあふれて捨てていた（2026-11-20）
static uint8_t txq[TXQ_LEN][BCDC_HEADER_LEN + 1514];
static uint16_t txq_len[TXQ_LEN];
static atomic_uint txq_head, txq_tail;   // head: 入れる、tail: 送る

void wifi_flush_tx(void)
{
    while (atomic_load(&txq_tail) != atomic_load(&txq_head)) {
        unsigned t = atomic_load(&txq_tail) % TXQ_LEN;
        if (!wifi_send_frame(SDPCM_DATA_CHANNEL, txq[t], txq_len[t], false))
            return;     // 送ってよい番号がない: 次の機会に
        wifi_chip_info.tx_data++;
        atomic_fetch_add(&txq_tail, 1);
    }
}

bool wifi_send_eth(const uint8_t *frame, uint32_t len)
{
    if (!wifi_chip_info.running || len > 1514)
        return false;
    static atomic_flag qlock = ATOMIC_FLAG_INIT;
    spin_lock(&qlock);
    unsigned h = atomic_load(&txq_head);
    bool ok = h - atomic_load(&txq_tail) < TXQ_LEN;
    if (ok) {
        uint8_t *b = txq[h % TXQ_LEN];
        b[0] = 2 << 4;      // BCDC の版 2
        b[1] = 0;           // 優先度
        b[2] = 0;           // インターフェース 0
        b[3] = 0;           // data_offset
        memcpy(b + BCDC_HEADER_LEN, frame, len);
        txq_len[h % TXQ_LEN] = (uint16_t)(BCDC_HEADER_LEN + len);
        atomic_store(&txq_head, h + 1);
    } else {
        wifi_chip_info.tx_dropped++;
    }
    spin_unlock(&qlock);
    if (ok && atomic_load_explicit(&offload, memory_order_relaxed) && cpu_id() != SVC_CORE) {
        __asm__ volatile("dsb sy\n\tsev" ::: "memory");    // サービスのコアが送る
        return ok;
    }
    if (ok && wifi_bus_trylock()) {
        wifi_flush_tx();
        wifi_bus_release(false);
    }
    return ok;
}

void wifi_set_rx_hook(void (*hook)(const uint8_t *frame, uint32_t len))
{
    wifi_rx_hook = hook;
}

#define IRQ_STORM 16
static unsigned irq_burst;      // 続けて、読むものがなかった割り込みの数

// タイマー割り込みから（10ms ごと。os/net/net.c の net_timer）。バスが空いていれば、届いたものを読み、待たせて
// いる送信を送る
void wifi_net_poll(void)
{
    if (!wifi_chip_info.running)
        return;
    if (atomic_load_explicit(&offload, memory_order_relaxed)) {
        // サービスのコアが例外で止まった（待機に戻った）ら、受信の仕事を取り戻す（コア 0 のこの後の読み出しで）
        if (!smp_busy(SVC_CORE))
            wifi_set_offload(false);
        else
            return;
    }
    if (!wifi_bus_trylock())
        return;
    wifi_poll_rx();
    wifi_flush_tx();
    wifi_bus_unlock();
}

// EMMC の割り込みから（コア 0）: チップが、読むものがあると知らせた
void wifi_handle_irq(void)
{
    wifi_chip_info.irqs++;
    // 読むものがないのに上がり続けたら（続けて IRQ_STORM 回）、割り込みはやめて 10ms ごとのタイマーだけにする。
    // 上がり続けると、コア 0 は割り込みから戻れず、シェルが動かなくなる（最初の版で起きた）
    if (!wifi_chip_info.running || !wifi_chip_info.irq_mode || irq_burst > IRQ_STORM) {
        if (wifi_chip_info.irq_mode) {
            wifi_chip_info.irq_mode = false;
            wifi_chip_info.irq_storms++;
        }
        sdio_card_irq_off();
        return;
    }
    if (atomic_load_explicit(&offload, memory_order_relaxed)) {
        // offload に切り替わる直前に上がったもの（offload の間はコア 0 に送らない）。サービスのコアが読む
        sdio_card_irq_gate(false);
        atomic_store_explicit(&rx_kick, true, memory_order_release);
        return;                         // 起こすのは irq.c の sev
    }
    if (!wifi_bus_trylock()) {
        sdio_card_irq_signal(false);    // 使っているところが、外すときに読む
        return;
    }
    uint64_t before = wifi_chip_info.rx_frames;
    wifi_poll_rx();
    wifi_flush_tx();
    irq_burst = wifi_chip_info.rx_frames != before ? 0 : irq_burst + 1;
    wifi_bus_unlock();
}

static void offload_update(void)
{
    bool on = atomic_load(&service_core_on) && atomic_load(&app_on);
    atomic_store(&offload, on);
    // サービスのコアがバスを持ったまま止まった（例外）: 外す（そのコアはもう動いていない）
    if (!on && cpu_id() != SVC_CORE && atomic_load(&wifi_bus_owner) == SVC_CORE && !smp_busy(SVC_CORE)) {
        wifi_bus_depth = 0;
        atomic_store_explicit(&wifi_bus_owner, -1, memory_order_release);
        klog_printf("wifi: the service core stopped while using the bus; released it");
    }
    if (wifi_chip_info.running && wifi_chip_info.irq_mode)
        sdio_card_irq_gate(!on);    // offload の間はコア 0 に送らない（サービスのコアが CARD の印を見る）
}

void wifi_set_offload(bool on)
{
    atomic_store(&service_core_on, on);
    offload_update();
}

// アプリが動いている間だけ、受信の仕事をサービスのコアでする（2026-12-03、ユーザーと合意（案 A））。サービスの
// コアは sshd の暗号なども受け持つので、いつもそこですると、Monocs へ送る速さが 3 分の 1 になった（scp 2.0 →
// 0.6MB/s）。シェルが待っているだけのときは、今までどおりコア 0 の割り込みで（ファイルの送信などは前の速さ）。
// コア 3 が速い・SD カードと SDIO を DMA にしたなどで足りるようになったら、ここを外していつもサービスのコアで
void wifi_offload_for_app(bool running)
{
    atomic_store(&app_on, running);
    offload_update();
}

bool wifi_offloaded(void)
{
    return atomic_load(&offload);
}

// サービスのコアから、回るたびに（os/kernel/svc.c の runner）。仕事をしたら true
bool wifi_core_poll(void)
{
    if (!wifi_chip_info.running || !atomic_load_explicit(&offload, memory_order_relaxed))
        return false;
    uint64_t now = timer_count();
    bool kick = atomic_load_explicit(&rx_kick, memory_order_acquire) ||
                (wifi_chip_info.irq_mode && sdio_card_irq_raised());
    bool due = now >= core_next_poll;
    bool tx = atomic_load(&txq_tail) != atomic_load(&txq_head);
    if (!kick && !due && !tx)
        return false;
    if (!wifi_bus_trylock())
        return false;       // シェルなどが使っている。次に回ってきたときに（kick は残す）
    if (kick)
        atomic_store_explicit(&rx_kick, false, memory_order_relaxed);
    if (due)
        core_next_poll = now + timer_freq() / TIMER_HZ;
    uint64_t before = wifi_chip_info.rx_frames, sent = wifi_chip_info.tx_data;
    wifi_poll_rx();
    wifi_flush_tx();
    bool work = wifi_chip_info.rx_frames != before || wifi_chip_info.tx_data != sent;
    if (kick && wifi_chip_info.irq_mode) {
        irq_burst = wifi_chip_info.rx_frames != before ? 0 : irq_burst + 1;
        if (irq_burst > IRQ_STORM) {    // 読むものがないのに上がり続けた: 割り込みをやめてタイマーだけに
            wifi_chip_info.irq_mode = false;
            wifi_chip_info.irq_storms++;
            sdio_card_irq_off();
        }
    }
    wifi_bus_unlock();   // 届いていれば読み、コントローラに CARD の印を立てさせる（wifi_bus_release）
    if (wifi_chip_info.rx_frames != before) {
        irq_wake_core0();   // 届いたものを待っているアプリ（コア 0 は wfi で眠っている）を起こす
        work = true;
    }
    return work;
}
