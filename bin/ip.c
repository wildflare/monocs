// ip: ネットワークの口・アドレス・経路を見る（Linux の iproute2 の ip と同じ書き方と出力の形。2026-11-27）
//   ip [-s] [-br] [-4|-6] addr|link|route [show] [dev NAME]
// 口は lo（ループバック。127.0.0.1。2026-12-11）、usb0（USB イーサネット。192.168.7.2）と wlan0（内蔵 Wi-Fi。DHCP）。
// 中身は OS の monocs_netif_list。
// Linux と違うところ: マルチキャストを使わないので MULTICAST の
// 印はない、qdisc・group・qlen と DHCP の残り時間（valid_lft）は出さない。IPv6 のアドレスと経路は 2026-12-22 から。アドレス・経路を変える
// （add・del・set）ことはできない
#include <monocs.h>
#include <arpa/inet.h>
#include <stdio.h>
#include <string.h>

static monocs_netif ifs[MONOCS_NETIF_MAX];
static int nifs;
static monocs_netif6 v6[32];
static int nv6;
static bool opt_stats, opt_brief, opt_4, opt_6;

static int prefix_len(uint32_t mask)
{
    uint32_t m = ntohl(mask);
    int n = 0;
    while (m & 0x80000000u) {
        n++;
        m <<= 1;
    }
    return n;
}

static const char *ip_str(uint32_t a, char *buf)
{
    struct in_addr in = {.s_addr = a};
    return inet_ntop(AF_INET, &in, buf, 16);
}

static bool is_lo(const monocs_netif *f)
{
    return f->kind == MONOCS_NETIF_LOOPBACK;
}

static const char *flags_str(const monocs_netif *f, char *buf, size_t size)
{
    if (is_lo(f)) {
        snprintf(buf, size, "<LOOPBACK%s>", f->up ? ",UP,LOWER_UP" : "");
        return buf;
    }
    snprintf(buf, size, "<%sBROADCAST%s%s>", f->up && !f->link ? "NO-CARRIER," : "", f->up ? ",UP" : "",
             f->up && f->link ? ",LOWER_UP" : "");
    return buf;
}

static const char *state_str(const monocs_netif *f)
{
    if (is_lo(f))
        return "UNKNOWN";   // Linux の lo と同じ
    return f->up && f->link ? "UP" : "DOWN";
}

static void mac_str(const uint8_t *m, char *buf)
{
    snprintf(buf, 18, "%02x:%02x:%02x:%02x:%02x:%02x", m[0], m[1], m[2], m[3], m[4], m[5]);
}

// 数を桁数にそろえて並べる（iproute2 の -s と同じく、見出しと数の長いほうに右詰め）
static void stats_table(const char *dir, const char *const *heads, const unsigned long long *vals, int n)
{
    int w[8];
    char num[8][24];
    for (int i = 0; i < n; i++) {
        snprintf(num[i], sizeof num[i], "%llu", vals[i]);
        int hl = (int)strlen(heads[i]), vl = (int)strlen(num[i]);
        w[i] = hl > vl ? hl : vl;
    }
    printf("    %s:", dir);
    for (int i = 0; i < n; i++)
        printf(" %*s", i == 0 ? w[i] + 1 : w[i], heads[i]);
    printf("\n    ");
    for (int i = 0; i < n; i++)
        printf("%*s ", i == 0 ? w[i] + 4 : w[i], num[i]);
    printf("\n");
}

static void show_link_line(int idx, const monocs_netif *f)
{
    char fl[64], mac[18];
    mac_str(f->mac, mac);
    if (opt_brief) {
        printf("%-16s %-14s %s %s \n", f->name, state_str(f), mac, flags_str(f, fl, sizeof fl));
        return;
    }
    printf("%d: %s: %s mtu %d state %s\n", idx, f->name, flags_str(f, fl, sizeof fl), f->mtu, state_str(f));
    if (is_lo(f))
        printf("    link/loopback %s brd 00:00:00:00:00:00\n", mac);
    else
        printf("    link/ether %s brd ff:ff:ff:ff:ff:ff\n", mac);
}

static void show_stats(const monocs_netif *f)
{
    static const char *const rx_h[] = {"bytes", "packets", "errors", "dropped", "missed", "mcast"};
    static const char *const tx_h[] = {"bytes", "packets", "errors", "dropped", "carrier", "collsns"};
    unsigned long long rx[] = {f->rx_bytes, f->rx_packets, 0, f->rx_dropped, 0, 0};
    unsigned long long tx[] = {f->tx_bytes, f->tx_packets, f->tx_errors, 0, 0, 0};
    stats_table("RX", rx_h, rx, 6);
    stats_table("TX", tx_h, tx, 6);
}

static bool match(const monocs_netif *f, const char *dev)
{
    return !dev || !strcmp(f->name, dev);
}

static int cmd_link(const char *dev)
{
    for (int i = 0; i < nifs; i++) {
        if (!match(&ifs[i], dev))
            continue;
        show_link_line(i + 1, &ifs[i]);
        if (opt_stats && !opt_brief)
            show_stats(&ifs[i]);
    }
    return 0;
}

static const char *ip6_str(const uint8_t *a, char *buf)
{
    return inet_ntop(AF_INET6, a, buf, INET6_ADDRSTRLEN);
}

static void show_inet6(int idx)
{
    for (int i = 0; i < nv6; i++) {
        const monocs_netif6 *a = &v6[i];
        char s[INET6_ADDRSTRLEN];
        if (a->ifindex != idx || a->router)
            continue;
        if (opt_brief) {
            printf("%s/%d ", ip6_str(a->addr, s), a->prefix);
            continue;
        }
        printf("    inet6 %s/%d scope %s %s%s%s%s\n", ip6_str(a->addr, s), a->prefix,
               a->scope == 0x10 ? "host" : a->scope == 0x20 ? "link" : "global", a->dynamic ? "dynamic " : "",
               a->tentative ? "tentative " : "", a->duplicated ? "dadfailed " : "", a->deprecated ? "deprecated " : "");
    }
}

static int cmd_addr(const char *dev)
{
    for (int i = 0; i < nifs; i++) {
        const monocs_netif *f = &ifs[i];
        if (!match(f, dev))
            continue;
        char a[16], b[16];
        int plen = prefix_len(f->netmask);
        if (opt_brief) {
            printf("%-16s %-14s ", f->name, state_str(f));
            if (f->addr && !opt_6)
                printf("%s/%d ", ip_str(f->addr, a), plen);
            if (!opt_4)
                show_inet6(i + 1);
            printf("\n");
            continue;
        }
        show_link_line(i + 1, f);
        if (opt_6) {
            ;
        } else if (f->addr && is_lo(f)) {
            printf("    inet %s/%d scope host %s\n", ip_str(f->addr, a), plen, f->name);
        } else if (f->addr) {
            uint32_t brd = f->addr | ~f->netmask;
            printf("    inet %s/%d brd %s scope global %s%s\n", ip_str(f->addr, a), plen, ip_str(brd, b),
                   f->dhcp ? "dynamic " : "", f->name);
        }
        if (!opt_4)
            show_inet6(i + 1);
        if (opt_stats)
            show_stats(f);
    }
    return 0;
}

// 既定のルーターと、ルーターの知らせの頭（/64）・リンクローカル
static int cmd_route6(const char *dev)
{
    char s[INET6_ADDRSTRLEN];
    for (int i = 0; i < nv6; i++) {
        const monocs_netif6 *a = &v6[i];
        if (a->router || a->scope == 0x10 || a->ifindex > nifs || !match(&ifs[a->ifindex - 1], dev))
            continue;
        uint8_t net[16] = {0};
        memcpy(net, a->addr, 8);
        printf("%s/64 dev %s proto %s", ip6_str(net, s), ifs[a->ifindex - 1].name, a->dynamic ? "ra" : "kernel");
        if (a->dynamic)
            printf(" expires %usec", (unsigned)a->valid_lft);
        printf(" \n");
    }
    for (int i = 0; i < nv6; i++) {
        const monocs_netif6 *a = &v6[i];
        if (a->router && a->ifindex <= nifs && match(&ifs[a->ifindex - 1], dev))
            printf("default via %s dev %s proto ra expires %usec \n", ip6_str(a->addr, s), ifs[a->ifindex - 1].name,
                   (unsigned)a->valid_lft);
    }
    return 0;
}

static int cmd_route(const char *dev)
{
    if (opt_6)
        return cmd_route6(dev);     // Linux と同じく、-6 がなければ IPv4 だけ
    char a[16], b[16];
    for (int i = 0; i < nifs; i++) {
        const monocs_netif *f = &ifs[i];
        if (match(f, dev) && f->is_default && f->gw && f->up && f->link)
            printf("default via %s dev %s%s src %s \n", ip_str(f->gw, a), f->name, f->dhcp ? " proto dhcp" : "",
                   ip_str(f->addr, b));
    }
    for (int i = 0; i < nifs; i++) {
        const monocs_netif *f = &ifs[i];
        if (!match(f, dev) || !f->addr || !f->up || !f->link || is_lo(f))
            continue;   // lo の経路は Linux でも main の表に出ない
        printf("%s/%d dev %s proto kernel scope link src %s \n", ip_str(f->addr & f->netmask, a),
               prefix_len(f->netmask), f->name, ip_str(f->addr, b));
    }
    return 0;
}

static void usage(FILE *out)
{
    fprintf(out, "Usage: ip [ OPTIONS ] OBJECT { COMMAND | help }\n"
                 "where  OBJECT := { address | link | route }\n"
                 "       OPTIONS := { -s[tatistics] | -br[ief] | -4 | -6 }\n"
                 "(Monocs: show only; the interfaces are lo, usb0 and wlan0)\n");
}

// iproute2 と同じく、短く書いてもよい（a・addr・l・r・ro など）
static bool is_word(const char *arg, const char *word, size_t min)
{
    size_t n = strlen(arg);
    return n >= min && n <= strlen(word) && !strncmp(arg, word, n);
}

int main(int argc, char **argv)
{
    int i = 1;
    for (; i < argc && argv[i][0] == '-'; i++) {
        const char *o = argv[i] + (argv[i][1] == '-' ? 2 : 1);
        if (is_word(o, "statistics", 1))
            opt_stats = true;
        else if (is_word(o, "brief", 2))
            opt_brief = true;
        else if (!strcmp(o, "4"))
            opt_4 = true;
        else if (!strcmp(o, "6"))
            opt_6 = true;
        else if (is_word(o, "color", 1) || is_word(o, "details", 1))
            ;   // 色・詳しく（どれも今の表示と同じ）
        else if (is_word(o, "help", 1)) {
            usage(stdout);
            return 0;
        } else {
            fprintf(stderr, "Option \"%s\" is unknown, try \"ip -help\".\n", argv[i]);
            return 255;
        }
    }
    if (i >= argc) {
        usage(stderr);
        return 255;
    }
    const char *obj = argv[i++];
    // COMMAND（show・list・ls のほかは変える操作なので断る）と dev NAME
    const char *dev = nullptr;
    for (; i < argc; i++) {
        if (is_word(argv[i], "show", 1) || is_word(argv[i], "list", 1) || !strcmp(argv[i], "ls"))
            continue;
        if (!strcmp(argv[i], "dev") && i + 1 < argc) {
            dev = argv[++i];
            continue;
        }
        if (is_word(argv[i], "help", 1)) {
            usage(stdout);
            return 0;
        }
        if (!strcmp(argv[i], "add") || is_word(argv[i], "delete", 3) || !strcmp(argv[i], "set") ||
            !strcmp(argv[i], "change") || !strcmp(argv[i], "replace") || !strcmp(argv[i], "flush")) {
            fprintf(stderr, "RTNETLINK answers: Operation not supported\n");
            return 2;
        }
        dev = argv[i];  // ip link show usb0 のように dev を省いた形
    }
    nifs = monocs_netif_list(ifs, MONOCS_NETIF_MAX);
    nv6 = monocs_netif6_list(v6, (int)(sizeof v6 / sizeof v6[0]));
    if (dev) {
        bool found = false;
        for (int k = 0; k < nifs; k++)
            found |= !strcmp(ifs[k].name, dev);
        if (!found) {
            fprintf(stderr, "Device \"%s\" does not exist.\n", dev);
            return 1;
        }
    }
    if (is_word(obj, "address", 1))
        return cmd_addr(dev);
    if (is_word(obj, "link", 1))
        return cmd_link(dev);
    if (is_word(obj, "route", 1))
        return cmd_route(dev);
    if (is_word(obj, "help", 1)) {
        usage(stdout);
        return 0;
    }
    fprintf(stderr, "Object \"%s\" is unknown, try \"ip help\".\n", obj);
    return 1;
}
