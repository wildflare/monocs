// monocs_capture.h: ネットワークの口を通るパケットの写しを受け取る（tcpdump・libpcap が使う。os/net/capture.c。2026-12-24）
// 同時に 1 つだけ。口を止めたり、パケットを変えたりはしない。lo のパケットには、Linux と同じく空のイーサネットの頭
// （14 バイト）を付ける
#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    int64_t time_us;            // 通った時刻（1970 年からのマイクロ秒。CLOCK_REALTIME と同じ）
    uint32_t len;               // パケットの長さ（イーサネットの頭から）
    uint32_t caplen;            // buf に写した長さ
    int ifindex;                // 口の番号（monocs_netif_list の並びで 1 から。if_nametoindex と同じ）
    bool out;                   // 送ったもの（偽 = 届いたもの。lo はいつも偽）
} monocs_capture_pkt;

// ifindex の口（0 = 全部）の写しを、1 つ snaplen バイトまで、合わせて bufsize バイト（0 = 2MB）までためる。
// 0 で成功、-1 は errno（EBUSY: ほかが使っている、ENXIO: 口がない、ENOMEM）
int monocs_capture_open(int ifindex, int snaplen, int bufsize);
// 1 つ受け取る。timeout_ms まで待つ（0 = 待たない、負 = いつまでも）。1 = 受け取った、0 = 時間切れ、-1 = 開いていない
int monocs_capture_read(monocs_capture_pkt *p, void *buf, int size, int timeout_ms);
void monocs_capture_close(void);
// 開いてから、ためた数と、いっぱいで捨てた数
void monocs_capture_stats(uint64_t *packets, uint64_t *dropped);
