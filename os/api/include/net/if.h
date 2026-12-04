// net/if.h: Linux（glibc）と同じ名前と関数のうち、口の名前と番号（2026-12-04。libevent が読む）。
// 口は Monocs のもの（usb0・wlan0。/usr/bin/ip と同じ）で、番号は 1 から（os/libc/linuxextra.c）
#pragma once

#define IF_NAMESIZE 16
#define IFNAMSIZ    IF_NAMESIZE

struct if_nameindex {
    unsigned int if_index;
    char *if_name;
};

unsigned int if_nametoindex(const char *ifname);
char *if_indextoname(unsigned int ifindex, char *ifname);
struct if_nameindex *if_nameindex(void);
void if_freenameindex(struct if_nameindex *ptr);
