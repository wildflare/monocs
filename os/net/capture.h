// パケットの写し（os/net/capture.c）。アプリには monocs_capture.h
#pragma once

#include <stdatomic.h>
#include <stdint.h>
#include "../api/include/monocs_capture.h"

extern atomic_bool net_capture_on;
void net_capture_frame(int ifindex, bool out, const void *frame, uint32_t len);

// 口の送り・受けの所から（使っていなければ、印を見るだけ）
static inline void net_capture(int ifindex, bool out, const void *frame, uint32_t len)
{
    if (atomic_load_explicit(&net_capture_on, memory_order_relaxed))
        net_capture_frame(ifindex, out, frame, len);
}

int capture_open(int ifindex, int snaplen, int bufsize);
int capture_read(monocs_capture_pkt *p, void *buf, int max, int timeout_ms);
void capture_stats(uint64_t *pkts, uint64_t *drops);
void capture_close(void);
void capture_close_owner(int owner);    // アプリ・サービスの終わりに
