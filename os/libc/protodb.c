// プロトコル・ネットワーク・サービスの名前（getprotobyname・getnetbyname・getservbyname など。netdb.h）。
// Linux は /etc/protocols・/etc/networks・/etc/services を読む。Monocs は同じ名前と番号の小さな表を持つ
#include <errno.h>
#include <stdio.h>
#include <stddef.h>
#include <string.h>
#include "../api/include/netdb.h"
#include "../api/include/arpa/inet.h"
#include "netdb_int.h"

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

// ---- サービスの名前（よく使うものだけの表。/etc/services は読まない） ----

static const struct { const char *name; int port; } services[] = {
    {"echo", 7}, {"discard", 9}, {"daytime", 13}, {"ftp-data", 20}, {"ftp", 21}, {"ssh", 22}, {"telnet", 23},
    {"smtp", 25}, {"time", 37}, {"domain", 53}, {"http", 80}, {"pop3", 110}, {"ntp", 123}, {"imap", 143},
    {"snmp", 161}, {"ldap", 389}, {"https", 443}, {"submission", 587}, {"imaps", 993}, {"pop3s", 995},
    {"mqtt", 1883}, {"http-alt", 8080},
};

int service_port(const char *name)
{
    for (size_t i = 0; i < sizeof services / sizeof services[0]; i++)
        if (!strcmp(services[i].name, name))
            return services[i].port;
    return -1;
}

const char *service_name(int port)
{
    for (size_t i = 0; i < sizeof services / sizeof services[0]; i++)
        if (services[i].port == port)
            return services[i].name;
    return nullptr;
}

struct servent *getservbyname(const char *name, const char *proto)
{
    static struct servent se;
    static char *aliases[1];
    static char pname[8];
    int port = service_port(name);
    if (port < 0)
        return nullptr;
    snprintf(pname, sizeof pname, "%s", proto ? proto : "tcp");
    se = (struct servent){(char *)name, aliases, (int)htons((uint16_t)port), pname};
    return &se;
}

struct servent *getservbyport(int port, const char *proto)
{
    const char *name = service_name(ntohs((uint16_t)port));
    return name ? getservbyname(name, proto) : nullptr;
}

static size_t serv_at;

struct servent *getservent(void)
{
    return serv_at < sizeof services / sizeof services[0] ? getservbyname(services[serv_at++].name, nullptr) : nullptr;
}

void setservent(int stayopen)
{
    (void)stayopen;
    serv_at = 0;
}

void endservent(void)
{
    serv_at = 0;
}
