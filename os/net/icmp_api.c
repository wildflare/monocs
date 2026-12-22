// ping のソケットの中身（ICMP の echo。2026-11-27、/usr/bin/ping）。ソケットの層（os/libc/socket.c）が
// socket(AF_INET, SOCK_DGRAM, IPPROTO_ICMP)（Linux の「ping のソケット」。iputils の ping もこれを使う）をここにつなぐ。
// 動きは Linux と同じ:
//   - 送るのは ICMP の頭（8 バイト）と中身。type は ICMP_ECHO（8）、code は 0 だけ。識別子（id）はソケットの番号
//     （bind の sin_port、なければ空いている番号）に置き換え、チェックサムもここで計算する
//   - 受け取るのは、識別子の合う echo の応答（ICMP_ECHOREPLY）の ICMP の頭と中身（IP の頭は除く）。TTL も覚える
// AF_INET6 の IPPROTO_ICMPV6 も同じ（type は 128・129。2026-12-22）
// lwIP の raw（MEMP_NUM_RAW_PCB 個）を 1 つずつ使い、届いた ICMP を見るだけで食べない（lwIP の icmp.c が echo の要求に
// 答えるのは今までどおり）。受信の枠・持ち主の作りは udp_api.c と同じ

#include <string.h>
#include "icmp_api.h"
#include "net.h"
#include "lwip/inet_chksum.h"
#include "lwip/ip_addr.h"
#include "lwip/pbuf.h"
#include "lwip/raw.h"
#include "timer.h"
#include "../kernel/svc.h"

#define MAX_SOCKS   4       // lwIP の MEMP_NUM_RAW_PCB（既定 4）まで
#define SLOTS       8
#define ICMP_MAX    1472    // 1 つの ICMP（1500 - IP 20 - 8 の余り。UDP と同じ）

typedef struct {
    uint16_t len;
    uint8_t ttl;
    ip_addr_t from;
    uint8_t data[ICMP_MAX];
} Echo;

typedef struct {
    bool used;
    int owner;
    bool v6;                // ICMPv6（AF_INET6・IPPROTO_ICMPV6）
    uint16_t id;            // ICMP の識別子（ホストの順）
    Echo slots[SLOTS];
    int head, count;
} Sock;

static Sock socks[MAX_SOCKS];
static struct raw_pcb *pcb, *pcb6;     // すべてのソケットで 1 つずつ（ICMP・ICMPv6 を受け取る）
static int nopen;
static uint16_t next_id = 1;

static bool valid(int h)
{
    return h >= 0 && h < MAX_SOCKS && socks[h].used;
}

static bool id_used(uint16_t id)
{
    for (int i = 0; i < MAX_SOCKS; i++)
        if (socks[i].used && socks[i].id == id)
            return true;
    return false;
}

// lwIP のコールバック（net_lock の中）。p は IP の頭から。食べない（0 を返す。lwIP がこの後も処理する）
static void deliver(struct pbuf *p, int hlen, bool v6, uint16_t id, uint8_t ttl, const ip_addr_t *addr);

static u8_t on_recv6(void *arg, struct raw_pcb *rp, struct pbuf *p, const ip_addr_t *addr)
{
    (void)arg;
    (void)rp;
    // raw_input は、IPv6 の頭の次が ICMPv6 のもの（拡張の頭がないもの）だけを渡す
    uint8_t h[40 + 8];
    if (p->tot_len >= sizeof h && pbuf_copy_partial(p, h, sizeof h, 0) == sizeof h && h[40] == 129 && h[41] == 0)
        deliver(p, 40, true, (uint16_t)(h[44] << 8 | h[45]), h[7], addr);
    return 0;
}

static u8_t on_recv(void *arg, struct raw_pcb *rp, struct pbuf *p, const ip_addr_t *addr)
{
    (void)arg;
    (void)rp;
    uint8_t ip[60 + 8];
    if (p->tot_len < 20 + 8 || pbuf_copy_partial(p, ip, 20, 0) != 20)
        return 0;
    int ihl = (ip[0] & 0x0F) * 4;
    if (ihl < 20 || p->tot_len < ihl + 8 || pbuf_copy_partial(p, ip + 20, (u16_t)(ihl - 20 + 8), 20) != ihl - 20 + 8)
        return 0;
    const uint8_t *icmp = ip + ihl;
    if (icmp[0] != 0 || icmp[1] != 0)   // ICMP_ECHOREPLY だけ
        return 0;
    deliver(p, ihl, false, (uint16_t)(icmp[4] << 8 | icmp[5]), ip[8], addr);
    return 0;
}

static void deliver(struct pbuf *p, int hlen, bool v6, uint16_t id, uint8_t ttl, const ip_addr_t *addr)
{
    for (int i = 0; i < MAX_SOCKS; i++) {
        Sock *s = &socks[i];
        if (!s->used || s->v6 != v6 || s->id != id || s->count == SLOTS)
            continue;
        Echo *e = &s->slots[(s->head + s->count) % SLOTS];
        int len = p->tot_len - hlen;
        if (len > ICMP_MAX)
            len = ICMP_MAX;
        e->len = (uint16_t)pbuf_copy_partial(p, e->data, (u16_t)len, (u16_t)hlen);
        e->ttl = ttl;
        ip_addr_copy(e->from, *addr);
        s->count++;
        break;
    }
}

int icmp_api_open(bool v6)
{
    if (!net_ready())
        return -1;
    uint64_t daif = net_lock();
    int h = -1;
    for (int i = 0; i < MAX_SOCKS; i++)
        if (!socks[i].used) {
            h = i;
            break;
        }
    if (h >= 0 && !pcb) {
        pcb = raw_new(IP_PROTO_ICMP);
        if (pcb)
            raw_recv(pcb, on_recv, nullptr);
    }
    if (h >= 0 && !pcb6) {
        pcb6 = raw_new_ip_type(IPADDR_TYPE_V6, IP6_NEXTH_ICMP6);
        if (pcb6) {
            raw_recv(pcb6, on_recv6, nullptr);
            pcb6->chksum_reqd = 1;      // ICMPv6 の頭の 2 バイト目
            pcb6->chksum_offset = 2;
        }
    }
    if (h < 0 || !pcb || !pcb6) {
        net_unlock(daif);
        return -1;
    }
    memset(&socks[h], 0, sizeof(Sock));
    socks[h].used = true;
    socks[h].owner = svc_owner();
    socks[h].v6 = v6;
    nopen++;
    net_unlock(daif);
    return h;
}

// 識別子を決める（id が 0 なら空いている番号）。0 で成功、-1 = 使われている
int icmp_api_bind(int h, int id)
{
    uint64_t daif = net_lock();
    int r = -1;
    if (valid(h)) {
        if (id == 0) {
            do
                id = next_id++;
            while (id == 0 || id_used((uint16_t)id));
        }
        if (!id_used((uint16_t)id) || socks[h].id == id) {
            socks[h].id = (uint16_t)id;
            r = 0;
        }
    }
    net_unlock(daif);
    return r;
}

int icmp_api_id(int h)
{
    uint64_t daif = net_lock();
    int id = valid(h) ? socks[h].id : -1;
    net_unlock(daif);
    return id;
}

// a に送る。buf は ICMP の頭と中身。送ったバイト数、-1 = 送れない、-2 = 中身が違う（EINVAL）
int icmp_api_sendto(int h, const net_addr *a, const void *buf, int len, int ttl)
{
    ip_addr_t addr;
    if (len < 8 || len > ICMP_MAX)
        return -2;
    const uint8_t *b = buf;
    if (b[0] != (a->family == 6 ? 128 : 8) || b[1] != 0)     // echo の要求・code 0 だけ（Linux と同じ）
        return -2;
    if (icmp_api_id(h) == 0)
        icmp_api_bind(h, 0);
    uint64_t daif = net_lock();
    if (!valid(h) || socks[h].v6 != (a->family == 6) || !net_addr_to_ip(a, &addr) || !net_reachable(&addr)) {
        net_unlock(daif);
        return -1;
    }
    struct raw_pcb *rp = socks[h].v6 ? pcb6 : pcb;
    struct pbuf *p = pbuf_alloc(PBUF_IP, (u16_t)len, PBUF_RAM);
    err_t err = ERR_MEM;
    if (p) {
        uint8_t *q = p->payload;
        memcpy(q, buf, (size_t)len);
        q[4] = (uint8_t)(socks[h].id >> 8);
        q[5] = (uint8_t)socks[h].id;
        q[2] = q[3] = 0;
        if (!socks[h].v6) {     // ICMPv6 は IP の頭も足すので、lwIP の raw が入れる（chksum_reqd）
            uint16_t sum = inet_chksum(q, (u16_t)len);
            memcpy(q + 2, &sum, 2);    // inet_chksum はネットワークの順の値を返す
        }
        rp->ttl = (u8_t)(ttl > 0 && ttl < 256 ? ttl : RAW_TTL);
        err = raw_sendto(rp, p, &addr);
        pbuf_free(p);
    }
    net_unlock(daif);
    return err == ERR_OK ? len : -1;
}

// 1 つ受け取る（待たない）。バイト数、-1 = まだない、-2 = ハンドルが違う
int icmp_api_recv(int h, void *buf, int len, net_addr *from, int *ttl)
{
    uint64_t daif = net_lock();
    if (!valid(h)) {
        net_unlock(daif);
        return -2;
    }
    Sock *s = &socks[h];
    if (!s->count) {
        net_unlock(daif);
        return -1;
    }
    Echo *e = &s->slots[s->head];
    int n = e->len < len ? e->len : len;
    memcpy(buf, e->data, (size_t)n);
    net_addr_from_ip(from, &e->from);
    if (ttl)
        *ttl = e->ttl;
    s->head = (s->head + 1) % SLOTS;
    s->count--;
    net_unlock(daif);
    return n;
}

int icmp_api_ready(int h, bool *readable)
{
    uint64_t daif = net_lock();
    int r = valid(h) ? 0 : -1;
    if (r == 0)
        *readable = socks[h].count > 0;
    net_unlock(daif);
    return r;
}

void icmp_api_close(int h)
{
    uint64_t daif = net_lock();
    if (valid(h)) {
        socks[h].used = false;
        if (--nopen == 0 && pcb) {
            raw_remove(pcb);
            raw_remove(pcb6);
            pcb = pcb6 = nullptr;
        }
    }
    net_unlock(daif);
}
