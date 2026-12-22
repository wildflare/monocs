// 名前から IP アドレスを引く（lwIP の DNS。待つ形。monocs.h の monocs_resolve、TCP・UDP の API の中からも）
//
// DNS のサーバーは、内蔵 Wi-Fi の DHCP がもらったもの（lwIP が自分で設定する）。Wi-Fi がつながっていなければ
// 引けない。lwIP は答えを TTL の間覚えている（DNS_TABLE_SIZE 個）ので、2 回目からはすぐ返る。
//
// 答えは lwIP のコールバック（net_lock の中、主に割り込み）で届く。待っている側が Ctrl-C などでいなくなっても
// よいように、答えを置く場所は静的な枠（SLOTS 個を順に使い回す）で、枠の世代が合うときだけ書く。
// 出典: lwIP の src/include/lwip/dns.h（dns_gethostbyname）

#include <stdio.h>
#include <string.h>
#include "dns_api.h"
#include "net.h"
#include "lwip/dns.h"
#include "timer.h"

#define SLOTS 8

static struct {
    uint32_t gen;
    bool done, ok;
    ip_addr_t addr;
} slots[SLOTS];
static uint32_t next_slot;

// lwIP のコールバック（net_lock の中）。arg は「世代 × SLOTS + 枠の番号」
static void on_found(const char *name, const ip_addr_t *addr, void *arg)
{
    (void)name;
    uintptr_t key = (uintptr_t)arg;
    unsigned i = key % SLOTS;
    if (slots[i].gen != key / SLOTS)
        return;     // 待っていた側はもういない
    slots[i].ok = addr != nullptr;
    if (addr)
        ip_addr_copy(slots[i].addr, *addr);
    slots[i].done = true;
}

// 問い合わせ 1 つ
typedef struct {
    int state;      // 1 = 引けた、0 = 待っている、-1 = 引けない
    unsigned i;
    uint32_t gen;
    ip_addr_t addr;
} Query;

static void query_start(Query *q, const char *name, u8_t type)
{
    uint64_t daif = net_lock();
    unsigned i = next_slot++ % SLOTS;
    uint32_t gen = ++slots[i].gen;
    slots[i].done = false;
    err_t err = dns_gethostbyname_addrtype(name, &q->addr, on_found, (void *)((uintptr_t)gen * SLOTS + i), type);
    net_unlock(daif);
    q->i = i;
    q->gen = gen;
    // ERR_OK = 覚えていた。ERR_INPROGRESS でもなければ、名前が長すぎる・サーバーがない・問い合わせの枠がない
    q->state = err == ERR_OK ? 1 : err == ERR_INPROGRESS ? 0 : -1;
}

static void query_poll(Query *q)
{
    if (q->state != 0)
        return;
    uint64_t daif = net_lock();
    if (slots[q->i].gen != q->gen) {
        q->state = -1;  // 枠を使い回された（同時に 8 つを超える問い合わせ）
    } else if (slots[q->i].done) {
        q->state = slots[q->i].ok ? 1 : -1;
        if (slots[q->i].ok)
            ip_addr_copy(q->addr, slots[q->i].addr);
    }
    net_unlock(daif);
}

int dns_api_resolve_na(const char *name, bool want4, bool want6, net_addr out[2], int timeout_ms)
{
    // NAME.local（mDNS）は、IPv6 の答えがないと時間切れまで待つので、どちらでもよければ IPv4 だけを引く
    size_t len = strlen(name);
    if (want4 && want6 && len > 6 && !strcmp(name + len - 6, ".local"))
        want6 = false;
    Query q[2] = {{.state = -1}, {.state = -1}};    // 0 = IPv6、1 = IPv4
    if (want6)
        query_start(&q[0], name, LWIP_DNS_ADDRTYPE_IPV6);
    if (want4)
        query_start(&q[1], name, LWIP_DNS_ADDRTYPE_IPV4);
    uint64_t start = timer_now_us();
    for (;;) {
        query_poll(&q[0]);
        query_poll(&q[1]);
        if ((q[0].state && q[1].state) || timer_now_us() - start >= (uint64_t)timeout_ms * 1000)
            break;
        cpu_idle();
    }
    int n = 0;
    uint64_t daif = net_lock();
    for (int k = 0; k < 2; k++)
        if (q[k].state == 1)
            net_addr_from_ip(&out[n++], &q[k].addr);
    net_unlock(daif);
    return n;
}

static int lookup(const char *name, ip_addr_t *addr, int timeout_ms, u8_t type);

int dns_api_lookup(const char *name, ip_addr_t *addr, int timeout_ms)
{
    // IPv4 で外に出られないときだけ IPv6 を先に
    bool v6_first = !net_has_ipv4_route() && net_has_global6();
    return lookup(name, addr, timeout_ms, v6_first ? LWIP_DNS_ADDRTYPE_IPV6_IPV4 : LWIP_DNS_ADDRTYPE_IPV4_IPV6);
}

static int lookup(const char *name, ip_addr_t *addr, int timeout_ms, u8_t type)
{
    if (!name || !*name)
        return -1;
    if (ipaddr_aton(name, addr))
        return 0;
    Query q;
    query_start(&q, name, type);
    uint64_t start = timer_now_us();
    for (;;) {
        query_poll(&q);
        if (q.state) {
            if (q.state == 1)
                ip_addr_copy(*addr, q.addr);
            return q.state == 1 ? 0 : -1;
        }
        if (timeout_ms >= 0 && timer_now_us() - start >= (uint64_t)timeout_ms * 1000)
            return -1;
        cpu_idle();     // 次の割り込みまで眠る（コア 0 だけ）
    }
}
int dns_api_resolve(const char *name, char *ip, int size, int timeout_ms)
{
    ip_addr_t addr;
    if (size < 16 || lookup(name, &addr, timeout_ms, LWIP_DNS_ADDRTYPE_IPV4) != 0 ||
        (IP_IS_V6(&addr) && size < 46))
        return -1;
    uint64_t daif = net_lock();     // ipaddr_ntoa_r は状態を持たないが、ほかと同じくロックの中で
    ipaddr_ntoa_r(&addr, ip, size);
    net_unlock(daif);
    return 0;
}
