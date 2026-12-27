// パケットの写し（monocs_capture.h。tcpdump・libpcap から）。口の送り・受けの所（net.c・net_wifi.c・net_lock.c）が
// net_capture を呼び、開いているときだけ、カーネル用のヒープの輪に写す。輪がいっぱいなら新しいほうを捨てて数える
// （口は待たせない）。絞り込みは受け取る側で（libpcap の pcap_filter）

#include <errno.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include "net.h"
#include "net_int.h"
#include "capture.h"
#include "../kernel/clock.h"
#include "cpu.h"
#include "timer.h"
#include "../kernel/spin.h"
#include "../kernel/svc.h"
#include "../libc/heap.h"

#define DEFAULT_SIZE    (2 * 1024 * 1024)
#define MIN_SIZE        (64 * 1024)
#define MAX_SIZE        (32 * 1024 * 1024)
#define FAKE_ETH        14

atomic_bool net_capture_on;

static atomic_flag lock = ATOMIC_FLAG_INIT;     // 割り込みの中（受信）とも取り合う
static uint8_t *ring;
static uint32_t size, head, used;               // head = 次に読む所。記録は [monocs_capture_pkt][中身] の並び
static uint32_t snap;
static int want_if, owner;
static uint64_t packets, dropped;

static void put(const void *p, uint32_t n)
{
    uint32_t at = (head + used) % size, first = n < size - at ? n : size - at;
    memcpy(ring + at, p, first);
    memcpy(ring, (const uint8_t *)p + first, n - first);
    used += n;
}

static void get(void *p, uint32_t n)            // p が NULL なら読み捨てる
{
    uint32_t first = n < size - head ? n : size - head;
    if (p) {
        memcpy(p, ring + head, first);
        memcpy((uint8_t *)p + first, ring, n - first);
    }
    head = (head + n) % size;
    used -= n;
}

void net_capture_frame(int ifindex, bool out, const void *frame, uint32_t len)
{
    // 折り返し（lo）は IP のパケットだけなので、空のイーサネットの頭を付ける（種類は IP の版から）
    uint8_t eth[FAKE_ETH] = {[12] = 0x08};
    uint32_t extra = ifindex == 1 ? FAKE_ETH : 0;
    if (extra && len && *(const uint8_t *)frame >> 4 == 6)
        eth[12] = 0x86, eth[13] = 0xDD;
    uint64_t daif = spin_lock_irq(&lock);
    if (ring && (want_if == 0 || want_if == ifindex)) {
        monocs_capture_pkt h = {.time_us = clock_realtime_us(), .len = len + extra, .ifindex = ifindex, .out = out};
        h.caplen = h.len < snap ? h.len : snap;
        if (sizeof h + h.caplen > size - used) {
            dropped++;
        } else {
            uint32_t e = extra < h.caplen ? extra : h.caplen;
            put(&h, sizeof h);
            put(eth, e);
            put(frame, h.caplen - e);
            packets++;
        }
    }
    spin_unlock_irq(&lock, daif);
    cpu_wake_waiters();
}

int capture_open(int ifindex, int snaplen, int bufsize)
{
    monocs_netif ifs[MONOCS_NETIF_MAX];
    int n = net_netif_list(ifs, MONOCS_NETIF_MAX);
    if (ifindex < 0 || ifindex > n || n == 0) {
        errno = ENXIO;
        return -1;
    }
    uint32_t want = bufsize <= 0 ? DEFAULT_SIZE : bufsize < MIN_SIZE ? MIN_SIZE : bufsize > MAX_SIZE ? MAX_SIZE : (uint32_t)bufsize;
    malloc_kernel_begin();                      // 割り込みが書くので、アプリのヒープには置かない
    uint8_t *b = malloc(want);
    malloc_kernel_end();
    if (!b) {
        errno = ENOMEM;
        return -1;
    }
    uint64_t daif = spin_lock_irq(&lock);
    bool busy = ring != nullptr;
    if (!busy) {
        ring = b;
        size = want;
        head = used = 0;
        snap = snaplen <= 0 ? 65535 : (uint32_t)snaplen;
        want_if = ifindex;
        owner = svc_owner();
        packets = dropped = 0;
        atomic_store(&net_capture_on, true);
    }
    spin_unlock_irq(&lock, daif);
    if (busy) {
        free(b);
        errno = EBUSY;
        return -1;
    }
    return 0;
}

int capture_read(monocs_capture_pkt *p, void *buf, int max, int timeout_ms)
{
    uint64_t start = timer_now_us();
    for (;;) {
        uint64_t daif = spin_lock_irq(&lock);
        if (!ring || owner != svc_owner()) {
            spin_unlock_irq(&lock, daif);
            errno = EBADF;
            return -1;
        }
        if (used) {
            get(p, sizeof *p);
            uint32_t n = max < 0 ? 0 : (uint32_t)max < p->caplen ? (uint32_t)max : p->caplen;
            get(buf, n);
            get(nullptr, p->caplen - n);
            p->caplen = n;
            spin_unlock_irq(&lock, daif);
            return 1;
        }
        spin_unlock_irq(&lock, daif);
        if (timeout_ms >= 0 && timer_now_us() - start >= (uint64_t)timeout_ms * 1000)
            return 0;
        cpu_wait();                             // 次の割り込みまで眠る
    }
}

void capture_stats(uint64_t *pkts, uint64_t *drops)
{
    uint64_t daif = spin_lock_irq(&lock);
    *pkts = packets;
    *drops = dropped;
    spin_unlock_irq(&lock, daif);
}

void capture_close_owner(int who)
{
    uint64_t daif = spin_lock_irq(&lock);
    uint8_t *b = ring && owner == who ? ring : nullptr;
    if (b) {
        ring = nullptr;
        atomic_store(&net_capture_on, false);
    }
    spin_unlock_irq(&lock, daif);
    free(b);                                    // カーネル用のヒープへ（番地で決まる）
}

void capture_close(void)
{
    capture_close_owner(svc_owner());
}
