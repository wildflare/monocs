// プロトコルとネットワークの名前（getprotobyname・getnetbyname など。netdb.h。2026-12-24。libpcap・tcpdump が使う）。
// Linux は /etc/protocols・/etc/networks を読む。Monocs は同じ名前と番号の小さな表を持つ
#include <errno.h>
#include <stddef.h>
#include <string.h>
#include "../api/include/netdb.h"

static char *none[1];

static const struct { char *name, *alias; int number; } protocols[] = {
    {"ip", "IP", 0}, {"icmp", "ICMP", 1}, {"igmp", "IGMP", 2}, {"ipencap", "IP-ENCAP", 4}, {"tcp", "TCP", 6},
    {"egp", "EGP", 8}, {"igp", "IGP", 9}, {"udp", "UDP", 17}, {"dccp", "DCCP", 33}, {"ipv6", "IPv6", 41},
    {"ipv6-route", "IPv6-Route", 43}, {"ipv6-frag", "IPv6-Frag", 44}, {"rsvp", "RSVP", 46}, {"gre", "GRE", 47},
    {"esp", "IPSEC-ESP", 50}, {"ah", "IPSEC-AH", 51}, {"ipv6-icmp", "IPv6-ICMP", 58}, {"ipv6-nonxt", "IPv6-NoNxt", 59},
    {"ipv6-opts", "IPv6-Opts", 60}, {"ospf", "OSPFIGP", 89}, {"pim", "PIM", 103}, {"vrrp", "VRRP", 112},
    {"l2tp", "L2TP", 115}, {"sctp", "SCTP", 132}, {"udplite", "UDPLite", 136},
};
#define NPROTO (sizeof protocols / sizeof protocols[0])

static struct protoent *proto_at(size_t i)
{
    static struct protoent p;
    static char *aliases[2];
    if (i >= NPROTO)
        return nullptr;
    aliases[0] = protocols[i].alias;
    p = (struct protoent){protocols[i].name, aliases, protocols[i].number};
    return &p;
}

struct protoent *getprotobyname(const char *name)
{
    size_t i = 0;
    while (i < NPROTO && strcmp(protocols[i].name, name) && strcmp(protocols[i].alias, name))
        i++;
    return proto_at(i);
}

struct protoent *getprotobynumber(int proto)
{
    size_t i = 0;
    while (i < NPROTO && protocols[i].number != proto)
        i++;
    return proto_at(i);
}

struct netent *getnetbyname(const char *name)
{
    static const struct { char *name; uint32_t net; } nets[] = {
        {"default", 0}, {"loopback", 0x7F000000}, {"link-local", 0xA9FE0000},       // Debian の /etc/networks と同じ
    };
    static struct netent n;
    for (size_t i = 0; i < sizeof nets / sizeof nets[0]; i++)
        if (!strcmp(nets[i].name, name)) {
            n = (struct netent){nets[i].name, none, AF_INET, nets[i].net};
            return &n;
        }
    h_errno = HOST_NOT_FOUND;
    return nullptr;
}

struct hostent *gethostbyaddr(const void *addr, socklen_t len, int type)
{
    (void)addr, (void)len, (void)type;
    h_errno = HOST_NOT_FOUND;
    return nullptr;
}
