// 機械の名前と mDNS（NAME.local）

#include <string.h>
#include "net.h"
#include "lwip/apps/mdns.h"
#include "../kernel/klog.h"
#include "net_int.h"

bool net_mdns_on;            // net_mdns_start の後
char net_host_name[64] = "monocs";   // /etc/hostname（net_mdns_start。gethostname・DHCP・mDNS）

// ---- 機械の名前と mDNS（2026-12-18。NAME.local の名前でつながる。lwIP の apps/mdns）----
// 名前は /etc/hostname の 1 行目（Linux と同じ。なければ monocs）。USB と Wi-Fi の口で、NAME.local の A のレコード
// と、_ssh._tcp（22）・_http._tcp（80）を知らせる。同じ名前の機械がいれば、lwIP が調べて（probing）知らせてくる
// ので、NAME-2・NAME-3… に変える（dmesg に書く）。Monocs から NAME.local を引くのは lwIP の dns.c
// （LWIP_DNS_SUPPORT_MDNS_QUERIES）

const char *net_hostname(void)
{
    return net_host_name;
}

static int mdns_suffix = 1;

static void mdns_result(struct netif *netif, u8_t result, s8_t slot)
{
    if (result != MDNS_PROBING_CONFLICT || slot >= 0 || mdns_suffix >= 9)
        return;
    char name[sizeof net_host_name + 4];
    snprintf(name, sizeof name, "%s-%d", net_host_name, ++mdns_suffix);
    klog_printf("mdns: %s.local is used by another machine; using %s.local on %c%c", net_host_name, name,
                netif->name[0], netif->name[1]);
    mdns_resp_rename_netif(netif, name);
    for (s8_t i = 0; i < MDNS_MAX_SERVICES; i++)
        mdns_resp_rename_service(netif, (u8_t)i, name);
}

// net_lock の中で
void net_mdns_add(struct netif *n)
{
    if (mdns_resp_add_netif(n, net_host_name) != ERR_OK)
        return;
    mdns_resp_add_service(n, net_host_name, "_ssh", DNSSD_PROTO_TCP, 22, nullptr, nullptr);
    mdns_resp_add_service(n, net_host_name, "_http", DNSSD_PROTO_TCP, 80, nullptr, nullptr);
}

void net_mdns_start(void)
{
    FILE *fp = fopen("/etc/hostname", "r");
    if (fp) {
        char buf[sizeof net_host_name];
        long n = (long)fread(buf, 1, sizeof buf - 1, fp);
        fclose(fp);
        size_t len = 0;
        // 1 行目の、名前に使える文字（英数字と -）だけ（RFC 1123）
        while (n > 0 && len < (size_t)n && ((buf[len] >= 'a' && buf[len] <= 'z') || (buf[len] >= 'A' && buf[len] <= 'Z') ||
                                            (buf[len] >= '0' && buf[len] <= '9') || buf[len] == '-'))
            len++;
        if (len > 0 && (len == (size_t)n || buf[len] == '\n' || buf[len] == '\r')) {
            memcpy(net_host_name, buf, len);
            net_host_name[len] = '\0';
        }
    }
    if (!net_started || net_mdns_on)
        return;
    uint64_t daif = net_lock();
    mdns_resp_init();
    mdns_resp_register_name_result_cb(mdns_result);
    net_mdns_on = true;
    if (net_usb_attached)
        net_mdns_add(&net_usb_if);
    if (net_wifi_attached)
        net_mdns_add(&net_wifi_if);
    net_unlock(daif);
}
