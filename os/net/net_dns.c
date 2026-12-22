// DNS のサーバーの一覧: DHCP・ルーターの知らせ（RDNSS）・DHCPv6 からのものをまとめる

#include <string.h>
#include "net.h"
#include "lwip/dns.h"
#include "net_int.h"

static ip_addr_t dns_last[DNS_MAX_SERVERS];                 // 最後に並べたもの
ip_addr_t net_dns_known[2][DNS_PER_FAMILY];              // [0] IPv4、[1] IPv6

void net_dns_apply(void)
{
    int n = 0;
    for (int f = 0; f < 2; f++)
        for (int i = 0; i < DNS_PER_FAMILY; i++)
            if (!ip_addr_isany(&net_dns_known[f][i]))
                dns_last[n++] = net_dns_known[f][i];
    for (; n < DNS_MAX_SERVERS; n++)
        ip_addr_set_any(false, &dns_last[n]);
    for (int i = 0; i < DNS_MAX_SERVERS; i++)
        dns_setserver((u8_t)i, &dns_last[i]);
}

void net_dns_merge(void)
{
    bool changed = false;
    for (int i = 0; i < DNS_MAX_SERVERS; i++) {
        const ip_addr_t *s = dns_getserver((u8_t)i);
        if (ip_addr_eq(s, &dns_last[i]))
            continue;
        changed = true;
        if (ip_addr_isany(s)) {     // 取り消された（RDNSS の寿命 0）
            for (int k = 0; k < DNS_PER_FAMILY; k++)
                if (ip_addr_eq(&net_dns_known[1][k], &dns_last[i]))
                    ip_addr_set_any(false, &net_dns_known[1][k]);
        } else if (i < DNS_PER_FAMILY) {
            net_dns_known[IP_IS_V6(s) ? 1 : 0][i] = *s;
        }
    }
    if (changed)
        net_dns_apply();
}

void net_dns_forget(void)
{
    memset(net_dns_known, 0, sizeof net_dns_known);
    net_dns_apply();
}

int net_dns_servers(net_addr *out, int max)
{
    uint64_t daif = net_lock();
    int n = 0;
    for (u8_t i = 0; i < DNS_MAX_SERVERS && n < max; i++)
        if (!ip_addr_isany(dns_getserver(i)))
            net_addr_from_ip(&out[n++], dns_getserver(i));
    net_unlock(daif);
    return n;
}
