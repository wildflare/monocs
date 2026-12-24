// ioctl の SIOCGIF*（ネットワークの口の名前・アドレス・印。Linux と同じ形。net/if.h・sys/ioctl.h。2026-12-24）。
// socket.c の socket_ioctl から。読むだけで、変えるもの（SIOCSIF*）は EPERM。Linux と同じく IPv4 だけ
#include <errno.h>
#include <string.h>
#include "../api/include/net/if.h"
#include "../api/include/netinet/in.h"
#include "../api/include/monocs_netinfo.h"
#include "../net/net.h"
#include "socket_os.h"

enum {      // sys/ioctl.h と同じ値（カーネルは picolibc の sys/ioctl.h とぶつかるので、ここに書く）
    GIFNAME = 0x8910, GIFCONF = 0x8912, GIFFLAGS = 0x8913, GIFADDR = 0x8915, GIFBRDADDR = 0x8919, GIFNETMASK = 0x891B,
    GIFMTU = 0x8921, GIFHWADDR = 0x8927, GIFINDEX = 0x8933,
};

static int fail(int e)
{
    errno = e;
    return -1;
}

static void put_addr(struct sockaddr *to, uint32_t addr)
{
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_addr.s_addr = addr};
    memcpy(to, &a, sizeof *to);
}

int ifreq_ioctl(unsigned long op, void *param)
{
    monocs_netif l[MONOCS_NETIF_MAX];
    int n = net_netif_list(l, MONOCS_NETIF_MAX), i = 0;
    if (!param)
        return fail(EFAULT);
    if (op == GIFCONF) {                            // IPv4 のアドレスのある口だけ（Linux と同じ）
        struct ifconf *c = param;
        int room = c->ifc_len / (int)sizeof(struct ifreq), k = 0;
        for (i = 0; i < n; i++) {
            if (!l[i].addr)
                continue;
            if (c->ifc_buf) {
                if (k == room)
                    break;
                memset(&c->ifc_req[k], 0, sizeof(struct ifreq));
                memcpy(c->ifc_req[k].ifr_name, l[i].name, IFNAMSIZ);
                put_addr(&c->ifc_req[k].ifr_addr, l[i].addr);
            }
            k++;
        }
        c->ifc_len = k * (int)sizeof(struct ifreq);
        return 0;
    }
    struct ifreq *r = param;
    if (op == GIFNAME) {
        if (r->ifr_ifindex < 1 || r->ifr_ifindex > n)
            return fail(ENODEV);
        memcpy(r->ifr_name, l[r->ifr_ifindex - 1].name, IFNAMSIZ);
        return 0;
    }
    while (i < n && strncmp(l[i].name, r->ifr_name, IFNAMSIZ) != 0)
        i++;
    if (i == n)
        return fail(ENODEV);
    const monocs_netif *f = &l[i];
    bool lo = f->kind == 2;         // MONOCS_NETIF_LOOPBACK（monocs.h）
    switch (op) {
    case GIFFLAGS:
        r->ifr_flags = (short)((f->up ? IFF_UP : 0) | (f->link ? IFF_RUNNING : 0) |
                               (lo ? IFF_LOOPBACK : IFF_BROADCAST | IFF_MULTICAST));
        return 0;
    case GIFADDR:
    case GIFNETMASK:
    case GIFBRDADDR:
        if (!f->addr)
            return fail(EADDRNOTAVAIL);
        put_addr(&r->ifr_addr, op == GIFADDR ? f->addr : op == GIFNETMASK ? f->netmask : lo ? 0 : f->addr | ~f->netmask);
        return 0;
    case GIFMTU:
        r->ifr_mtu = f->mtu;
        return 0;
    case GIFHWADDR:
        memset(&r->ifr_hwaddr, 0, sizeof r->ifr_hwaddr);
        r->ifr_hwaddr.sa_family = lo ? 772 : 1;     // ARPHRD_LOOPBACK・ARPHRD_ETHER
        memcpy(r->ifr_hwaddr.sa_data, f->mac, 6);
        return 0;
    case GIFINDEX:
        r->ifr_ifindex = i + 1;
        return 0;
    default:
        return fail(EPERM);
    }
}
