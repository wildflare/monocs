// net/if.h: Linux（glibc）と同じ名前と関数のうち、口の名前と番号（2026-12-04。libevent が読む）。
// struct ifreq と ioctl の SIOCGIF*（sys/ioctl.h）は 2026-12-24 から（libpcap が読む。os/libc/ifreq.c。変えるほうはない）。
// 口は Monocs のもの（usb0・wlan0。/usr/bin/ip と同じ）で、番号は 1 から（os/libc/linuxextra.c）
#pragma once

#include "../sys/socket.h"

#define IF_NAMESIZE 16
#define IFNAMSIZ    IF_NAMESIZE

enum {
    IFF_UP = 0x1, IFF_BROADCAST = 0x2, IFF_DEBUG = 0x4, IFF_LOOPBACK = 0x8, IFF_POINTOPOINT = 0x10, IFF_NOTRAILERS = 0x20,
    IFF_RUNNING = 0x40, IFF_NOARP = 0x80, IFF_PROMISC = 0x100, IFF_ALLMULTI = 0x200, IFF_MULTICAST = 0x1000,
};
#define IFF_UP          IFF_UP
#define IFF_BROADCAST   IFF_BROADCAST
#define IFF_LOOPBACK    IFF_LOOPBACK
#define IFF_POINTOPOINT IFF_POINTOPOINT
#define IFF_RUNNING     IFF_RUNNING
#define IFF_NOARP       IFF_NOARP
#define IFF_PROMISC     IFF_PROMISC
#define IFF_ALLMULTI    IFF_ALLMULTI
#define IFF_MULTICAST   IFF_MULTICAST

struct ifreq {
    char ifr_name[IFNAMSIZ];
    union {
        struct sockaddr ifru_addr, ifru_dstaddr, ifru_broadaddr, ifru_netmask, ifru_hwaddr;
        short ifru_flags;
        int ifru_ivalue, ifru_mtu;
        char ifru_slave[IFNAMSIZ], ifru_newname[IFNAMSIZ];
        char *ifru_data;
        long pad[3];            // Linux の struct ifmap と同じ大きさ
    } ifr_ifru;
};
#define ifr_addr        ifr_ifru.ifru_addr
#define ifr_dstaddr     ifr_ifru.ifru_dstaddr
#define ifr_broadaddr   ifr_ifru.ifru_broadaddr
#define ifr_netmask     ifr_ifru.ifru_netmask
#define ifr_hwaddr      ifr_ifru.ifru_hwaddr
#define ifr_flags       ifr_ifru.ifru_flags
#define ifr_metric      ifr_ifru.ifru_ivalue
#define ifr_ifindex     ifr_ifru.ifru_ivalue
#define ifr_mtu         ifr_ifru.ifru_mtu
#define ifr_data        ifr_ifru.ifru_data
#define ifr_newname     ifr_ifru.ifru_newname

struct ifconf {
    int ifc_len;                // 入れ物の大きさ → 書いた大きさ（バイト）
    union {
        char *ifcu_buf;
        struct ifreq *ifcu_req;
    } ifc_ifcu;
};
#define ifc_buf         ifc_ifcu.ifcu_buf
#define ifc_req         ifc_ifcu.ifcu_req

struct if_nameindex {
    unsigned int if_index;
    char *if_name;
};

unsigned int if_nametoindex(const char *ifname);
char *if_indextoname(unsigned int ifindex, char *ifname);
struct if_nameindex *if_nameindex(void);
void if_freenameindex(struct if_nameindex *ptr);
