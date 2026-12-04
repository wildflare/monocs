// SD カードへの書き出しの記録を UDP で送る（電源断の調べ用。tools/test/power/）
//
// シェルの `wbtrace HOST PORT [FULL_BELOW]`・`wbtrace off`。入れている間、os/fs/diskio.c の書き出しの前後に、
// 書くセクタの範囲と中身（FULL_BELOW より前のセクタ = FAT の領域は 512 バイトすべて、ほかは FNV-1a の指紋）を
// HOST:PORT に送る。電源が切れた後で、SD カードに残った中身と比べて、カードが書き終えたと答えたものを
// 古い中身に戻したのか、Monocs がその形で書いたのかを見分ける。
// 送るのは書き出しの中（VFS のロックの中）。lwIP の pcb を自分で持つ（アプリの終わりに閉じられないように）。
// 送れなかった（lwIP のメモリが足りない）ものは数える。受ける側が通し番号で抜けを見る。
//
// パケット: 頭 32 バイト（"WBT1"、通し番号、種類、セクタ、数、ok、時刻 µs）の後に
//   種類 0 書き始め（sector・count = 範囲）、1 指紋（sector から count 個の u32）、2 中身（sector の 512 バイト）、
//   3 書き終わり（範囲と ok）

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "wbtrace.h"
#include "net.h"
#include "lwip/ip_addr.h"
#include "lwip/pbuf.h"
#include "lwip/udp.h"
#include "../drivers/timer.h"

void diskio_set_trace(void (*fn)(bool after, uint32_t start, uint32_t count, const uint8_t *buf, bool ok));

typedef struct {
    char magic[4];
    uint32_t seq, kind, sector, count, ok;
    uint64_t t_us;
} Head;

#define HASHES_PER_PACKET 300

static struct udp_pcb *pcb;
static ip_addr_t dest;
static uint16_t dest_port;
static uint32_t full_below, seq, lost;
static bool enabled;

static uint32_t fnv(const uint8_t *p, size_t n)
{
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < n; i++)
        h = (h ^ p[i]) * 16777619u;
    return h;
}

static void send_packet(uint32_t kind, uint32_t sector, uint32_t count, uint32_t ok, const void *body, size_t len)
{
    Head h = {{'W', 'B', 'T', '1'}, seq++, kind, sector, count, ok, timer_now_us()};
    uint64_t daif = net_lock();
    struct pbuf *p = pcb ? pbuf_alloc(PBUF_TRANSPORT, (u16_t)(sizeof h + len), PBUF_RAM) : nullptr;
    err_t err = ERR_MEM;
    if (p) {
        memcpy(p->payload, &h, sizeof h);
        if (len)
            memcpy((uint8_t *)p->payload + sizeof h, body, len);
        err = udp_sendto(pcb, p, &dest, dest_port);
        pbuf_free(p);
    }
    if (err != ERR_OK)
        lost++;
    net_unlock(daif);
}

static void trace(bool after, uint32_t start, uint32_t count, const uint8_t *buf, bool ok)
{
    if (after) {
        send_packet(3, start, count, ok, nullptr, 0);
        return;
    }
    send_packet(0, start, count, 0, nullptr, 0);
    uint32_t hashes[HASHES_PER_PACKET];
    for (uint32_t i = 0; i < count;) {
        uint32_t s = start + i;
        if (s < full_below) {
            send_packet(2, s, 1, 0, buf + (size_t)i * 512, 512);
            i++;
            continue;
        }
        uint32_t k = 0;
        while (i + k < count && k < HASHES_PER_PACKET && start + i + k >= full_below) {
            hashes[k] = fnv(buf + (size_t)(i + k) * 512, 512);
            k++;
        }
        send_packet(1, s, k, 0, hashes, k * 4);
        i += k;
    }
}

int cmd_wbtrace(int argc, char **argv)
{
    if (argc >= 2 && !strcmp(argv[1], "off")) {
        diskio_set_trace(nullptr);
        enabled = false;
    } else if (argc >= 3) {
        ip_addr_t a;
        if (!ipaddr_aton(argv[1], &a)) {
            fprintf(stderr, "wbtrace: %s: not an IPv4 address\n", argv[1]);
            return 1;
        }
        uint64_t daif = net_lock();
        if (!pcb)
            pcb = udp_new();
        dest = a;
        dest_port = (uint16_t)atoi(argv[2]);
        net_unlock(daif);
        if (!pcb) {
            fprintf(stderr, "wbtrace: no memory for a UDP socket\n");
            return 1;
        }
        full_below = argc >= 4 ? (uint32_t)strtoul(argv[3], nullptr, 0) : 0;
        seq = lost = 0;
        diskio_set_trace(trace);
        enabled = true;
    } else if (argc >= 2) {
        fprintf(stderr, "usage: wbtrace [HOST PORT [FULL_BELOW] | off]\n");
        return 2;
    }
    printf("wbtrace: %s, %u packets sent, %u not sent\n", enabled ? "on" : "off", (unsigned)seq, (unsigned)lost);
    return 0;
}
