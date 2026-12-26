// lwIP を呼ぶときのロックと、折り返し（127.0.0.1・自分のアドレスあて）の受け渡し

#include <stdatomic.h>
#include <string.h>
#include "net.h"
#include "lwip/priv/tcp_priv.h"
#include "timer.h"
#include "cpu.h"
#include "net_int.h"
#include "tcp_int.h"
#include "lwip/timeouts.h"
#include "capture.h"

// ---- ロック ----

static atomic_int lock_owner = -1;
int net_lock_owner(void) { return atomic_load_explicit(&lock_owner, memory_order_relaxed); }

static int lock_depth;

// 折り返したパケットを渡している間（net_input_kind: 自分の中から届いたもの）
bool net_in_loop_poll;
uint64_t net_lo_rx, net_lo_rx_bytes;     // ip -s link の lo

// 折り返した TCP の、データのない ACK だけの枠で、同じ接続の前のものとまったく同じ（seq・ack・窓）ものは渡さない。
// lwIP は、自分の受信の窓が 0 のときに届いた長さ 0 の枠を「窓の外」として、すぐ ACK を返す（tcp_in.c の
// tcp_receive の終わり）。両側の窓が 0（どちらのアプリも読まずに送り続けている）だと、ACK を返し合い続け、
// 折り返しでは間がないので net_lock の中で止まらなくなった（2026-12-11）。折り返しでは枠が失われないので、
// 同じ ACK を 2 回渡しても何も伝わらない（窓が開いた知らせ・新しいデータは値が変わるので渡る）
#define LO_ACKS 32
static struct {
    uint8_t src[16], dst[16];   // IPv4 は頭の 4 バイト
    uint32_t ports;
    uint32_t seq, ack, wnd;
} lo_acks[LO_ACKS];

static uint64_t lo_dup_acks;

static bool loop_dup_ack(const struct pbuf *q)
{
    const uint8_t *b = q->payload;
    if (q->len < 20)
        return false;
    unsigned ihl, total;
    uint8_t src[16] = {0}, dst[16] = {0};
    if ((b[0] >> 4) == 4 && b[9] == 6) {
        ihl = (b[0] & 15) * 4u;
        total = (unsigned)(b[2] << 8 | b[3]);
        memcpy(src, b + 12, 4);
        memcpy(dst, b + 16, 4);
    } else if ((b[0] >> 4) == 6 && q->len >= 40 && b[6] == 6) {     // IPv6（拡張の頭なしの TCP）
        ihl = 40;
        total = 40 + (unsigned)(b[4] << 8 | b[5]);
        memcpy(src, b + 8, 16);
        memcpy(dst, b + 24, 16);
    } else {
        return false;
    }
    if (q->len < ihl + 20 || total > q->len)
        return false;
    const uint8_t *t = b + ihl;
    unsigned doff = (t[12] >> 4) * 4u;
    if ((t[13] & 0x3f) != 0x10 || total != ihl + doff)   // ACK だけ（SYN・FIN・RST・PSH・URG なし）、データなし
        return false;
    uint32_t ports = (uint32_t)(t[0] << 24 | t[1] << 16 | t[2] << 8 | t[3]);
    uint32_t seq = (uint32_t)t[4] << 24 | (uint32_t)t[5] << 16 | (uint32_t)t[6] << 8 | t[7];
    uint32_t ack = (uint32_t)t[8] << 24 | (uint32_t)t[9] << 16 | (uint32_t)t[10] << 8 | t[11];
    uint32_t wnd = (uint32_t)(t[14] << 8 | t[15]);
    unsigned h = (ports ^ (ports >> 13)) % LO_ACKS;
    if (!memcmp(lo_acks[h].src, src, 16) && !memcmp(lo_acks[h].dst, dst, 16) && lo_acks[h].ports == ports &&
        lo_acks[h].seq == seq && lo_acks[h].ack == ack && lo_acks[h].wnd == wnd)
        return true;
    memcpy(lo_acks[h].src, src, 16);
    memcpy(lo_acks[h].dst, dst, 16);
    lo_acks[h].ports = ports;
    lo_acks[h].seq = seq;
    lo_acks[h].ack = ack;
    lo_acks[h].wnd = wnd;
    return false;
}

// 折り返しの待ち行列（ループバック: lo と、自分のアドレスあて。lwipopts.h）に何かあれば渡す。渡したものへの返事
// （TCP の ACK など）がまた入るので、空になるまで（念のため 256 回まで。残りは次の net_unlock か 10ms ごとの
// タイマーで）。net_lock の中で
static void loop_poll(void)
{
    for (int round = 0; round < 256; round++) {
        bool any = false;
        struct netif *n;
        NETIF_FOREACH(n)
            any = any || n->loop_first;
        if (!any)
            return;
        net_in_loop_poll = true;
        NETIF_FOREACH(n) {
            // 今たまっている分だけを渡す（渡したものへの返事は、次の回に。lwIP の netif_poll は空になるまで
            // 渡し続ける）。折り返すパケットは 1 つの pbuf（netif_loop_output が PBUF_RAM に写す）
            struct pbuf *q = n->loop_first;
            n->loop_first = n->loop_last = nullptr;
            while (q) {
                struct pbuf *next = q->next;
                q->next = nullptr;
                if (loop_dup_ack(q)) {
                    lo_dup_acks++;
                    pbuf_free(q);
                } else {
                    net_lo_rx++;
                    net_capture(1, false, q->payload, q->len);
                    net_lo_rx_bytes += q->tot_len;
                    q->if_idx = netif_get_index(n);
                    // lo（127.0.0.1/8）は、Linux と同じく 127.0.0.0/8 のどのアドレスあても受け取る。lwIP は口の
                    // アドレスあてしか受け取らないので、渡す間だけ口のアドレスをあて先にする（lwIP は無改造。
                    // netif_set_ipaddr は、そのアドレスの接続を閉じる知らせを出すので使わない）
                    ip4_addr_t *own = (ip4_addr_t *)netif_ip_addr4(n);
                    ip4_addr_t saved = *own;
                    const struct ip_hdr *h = q->len >= sizeof(struct ip_hdr) ? q->payload : nullptr;
                    bool other127 = h && IPH_V(h) == 4 && ip4_addr_isloopback(&saved) &&
                                    ip4_addr_isloopback(&h->dest) && !ip4_addr_eq(&h->dest, &saved);
                    if (other127)
                        ip4_addr_copy(*own, h->dest);
                    if (ip_input(q, n) != ERR_OK)
                        pbuf_free(q);
                    if (other127)
                        *own = saved;
                }
                q = next;
            }
        }
        net_in_loop_poll = false;
    }
}

uint64_t net_lock(void)
{
    uint64_t daif = cpu_irq_save();
    int me = cpu_id();
    if (atomic_load_explicit(&lock_owner, memory_order_relaxed) == me) {
        lock_depth++;
        return daif;
    }
    int expected = -1;
    SpinWait w = {0};
    while (!atomic_compare_exchange_weak_explicit(&lock_owner, &expected, me, memory_order_acquire,
                                                  memory_order_relaxed)) {
        expected = -1;
        cpu_relax_wait(&w);
    }
    lock_depth = 1;
    return daif;
}

// 10ms ごとの仕事（lwIP のタイマー。TCP の送り直しなど）。コア 0 のタイマー割り込みは、印を置くだけにできる:
//   - アプリの間（offload）は、サービスのコアがする（net_core_poll）。返事の来ない TCP の窓いっぱいの送り直しは 1 回
//     200〜320µs かかり、その間 main も止まっていた。サービスのコアが 0.1 秒答えなければ、コア 0 がする
//   - ロックがふさがっていたら待たずに、持っているコアが外す前にする。待つと main も止まる（最大 36µs）。印を見落として
//     外されても、次の 10ms でまた試す
// どちらも 2026-12-27 に、USB で受け取り続けながら tools/timing/usblong.py（-i 1001・-i 201）で見つけた
#define TICKS_PATIENCE 10
static atomic_bool tick_due;
static atomic_uint ticks_waiting;       // サービスのコアを待っている回数

void net_tick(bool offload)
{
    atomic_store_explicit(&tick_due, true, memory_order_relaxed);
    if (!offload)
        atomic_store_explicit(&ticks_waiting, 0, memory_order_relaxed);
    else if (atomic_fetch_add_explicit(&ticks_waiting, 1, memory_order_relaxed) < TICKS_PATIENCE)
        return;
    uint64_t daif = cpu_irq_save();
    int expected = -1, me = cpu_id();
    if (atomic_compare_exchange_strong_explicit(&lock_owner, &expected, me, memory_order_acquire, memory_order_relaxed)) {
        lock_depth = 1;
        net_unlock(daif);
    } else {
        cpu_irq_restore(daif);
    }
}

// サービスのコアから、回るたびに（os/kernel/svc_run.c）
void net_core_poll(void)
{
    atomic_store_explicit(&ticks_waiting, 0, memory_order_relaxed);
    if (atomic_load_explicit(&tick_due, memory_order_relaxed))
        net_unlock(net_lock());
}

void net_unlock(uint64_t daif)
{
    if (lock_depth == 1 && atomic_load_explicit(&tick_due, memory_order_relaxed)) {
        atomic_store_explicit(&tick_due, false, memory_order_relaxed);
        sys_check_timeouts();
        tcp_loss_timer();
    }
    if (lock_depth == 1 && net_started)
        loop_poll();    // 折り返したパケットを、すぐ相手に渡す（タイマーを待つと、往復ごとに最大 10ms 遅れる）
    if (--lock_depth == 0)
        atomic_store_explicit(&lock_owner, -1, memory_order_release);
    cpu_irq_restore(daif);
}

// lwIP の時刻（ミリ秒）
u32_t sys_now(void)
{
    return (u32_t)(timer_now_us() / 1000);
}
