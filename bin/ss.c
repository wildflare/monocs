// ss [-t] [-u] [-l] [-a] [-n] [-H] [-4|-6]: TCP・UDP の接続と待ち受け（iproute2 の ss と同じ書き方と出力の形。2026-11-27）。
// 既定は TCP の接続（待ち受けを除く）。-l は待ち受けだけ、-a は両方。-u は UDP（つなぎ先のないものは UNCONN）。
// -n がなければ、よく使うポートは名前で出す（getservbyport）。-p（プロセス）は Monocs にプロセスがないので出さない。
// 中身は OS の monocs_netconn_list・monocs_netconn6_list（lwIP の一覧）
#define _GNU_SOURCE
#include <monocs.h>
#include <arpa/inet.h>
#include <getopt.h>
#include <net/if.h>
#include <netdb.h>
#include <stdio.h>
#include <string.h>

#define MAXC 128

static const char *state_name(int proto, int st)
{
    if (proto == 17)
        return st == MONOCS_TCP_ESTABLISHED ? "ESTAB" : "UNCONN";
    static const char *const names[] = {"CLOSE", "LISTEN", "SYN-SENT", "SYN-RECV", "ESTAB", "FIN-WAIT-1",
                                        "FIN-WAIT-2", "CLOSE-WAIT", "CLOSING", "LAST-ACK", "TIME-WAIT"};
    return st >= 0 && st <= 10 ? names[st] : "UNKNOWN";
}

static bool numeric;

// "[fe80::1]%wlan0"（ss と同じ形）。両方で待つ口は "*"
static void ip6_text(char *buf, size_t size, const uint8_t a[16], uint32_t scope, bool dual)
{
    char ip[INET6_ADDRSTRLEN], name[IF_NAMESIZE];
    if (dual) {
        snprintf(buf, size, "*");
        return;
    }
    inet_ntop(AF_INET6, a, ip, sizeof ip);
    if (scope && if_indextoname(scope, name))
        snprintf(buf, size, "[%s]%%%s", ip, name);
    else
        snprintf(buf, size, "[%s]", ip);
}

static void ip4_text(char *buf, size_t size, uint32_t a)
{
    struct in_addr in = {.s_addr = a};
    if (a)
        inet_ntop(AF_INET, &in, buf, (socklen_t)size);
    else
        snprintf(buf, size, "*");
}

static void addr_port(char *buf, size_t size, const char *ip, uint16_t port, int proto, bool any_port)
{
    if (any_port || port == 0) {
        snprintf(buf, size, "%s:*", ip);
        return;
    }
    struct servent *se = numeric ? nullptr : getservbyport(htons(port), proto == 6 ? "tcp" : "udp");
    if (se)
        snprintf(buf, size, "%s:%s", ip, se->s_name);
    else
        snprintf(buf, size, "%s:%u", ip, port);
}

int main(int argc, char **argv)
{
    static const struct option longs[] = {{"tcp", no_argument, nullptr, 't'},       {"udp", no_argument, nullptr, 'u'},
                                          {"listening", no_argument, nullptr, 'l'}, {"all", no_argument, nullptr, 'a'},
                                          {"numeric", no_argument, nullptr, 'n'},   {"no-header", no_argument, nullptr, 'H'},
                                          {"processes", no_argument, nullptr, 'p'}, {}};
    bool v4 = true, v6 = true, tcp = false, udp = false, listening = false, all = false, header = true;
    int c;
    while ((c = getopt_long(argc, argv, "tulanHp46e", longs, nullptr)) != -1) {
        switch (c) {
        case 't': tcp = true; break;
        case 'u': udp = true; break;
        case 'l': listening = true; break;
        case 'a': all = true; break;
        case 'n': numeric = true; break;
        case 'H': header = false; break;
        case '4': v6 = false; break;
        case '6': v4 = false; break;
        case 'p': case 'e': break;
        default: fprintf(stderr, "Usage: ss [ OPTIONS ]\n"); return 1;
        }
    }
    if (!tcp && !udp)
        tcp = udp = true;
    static monocs_netconn conns[MAXC];
    static monocs_netconn6 conns6[MAXC];
    int n = v4 ? monocs_netconn_list(conns, MAXC) : 0;
    int n6 = v6 ? monocs_netconn6_list(conns6, MAXC) : 0;
    // 先に文字にして、欄の幅をそろえる
    struct {
        const char *net, *state;
        unsigned rq, sq;
        char local[80], peer[80];
    } rows[2 * MAXC];
    int nr = 0;
    bool both = tcp && udp;
    for (int i = 0; i < n + n6; i++) {
        // どちらも同じ形に
        struct { int proto, state; bool raddr; uint32_t sendq, recvq; uint16_t lport, rport; } e, *k = &e;
        char lip[70], rip[70];
        if (i < n) {
            const monocs_netconn *a = &conns[i];
            e = (typeof(e)){a->proto, a->state, a->raddr != 0, a->sendq, a->recvq, a->lport, a->rport};
            ip4_text(lip, sizeof lip, a->laddr);
            ip4_text(rip, sizeof rip, a->raddr);
        } else {
            static const uint8_t zero[16];
            const monocs_netconn6 *a = &conns6[i - n];
            e = (typeof(e)){a->proto, a->state, memcmp(a->raddr, zero, 16) != 0, a->sendq, a->recvq, a->lport, a->rport};
            ip6_text(lip, sizeof lip, a->laddr, a->lscope, a->dual);
            ip6_text(rip, sizeof rip, a->raddr, a->rscope, a->dual);
        }
        bool is_tcp = k->proto == 6;
        if ((is_tcp && !tcp) || (!is_tcp && !udp))
            continue;
        bool listen = is_tcp ? k->state == MONOCS_TCP_LISTEN : !k->raddr;
        if (!all && listening != listen)
            continue;
        if (is_tcp && k->state == MONOCS_TCP_CLOSED)
            continue;
        rows[nr].net = is_tcp ? "tcp" : "udp";
        rows[nr].state = state_name(k->proto, !is_tcp && k->raddr ? MONOCS_TCP_ESTABLISHED : k->state);
        rows[nr].rq = k->recvq;
        rows[nr].sq = k->sendq;
        addr_port(rows[nr].local, sizeof rows[nr].local, lip, k->lport, k->proto, false);
        addr_port(rows[nr].peer, sizeof rows[nr].peer, rip, k->rport, k->proto, listen);
        nr++;
    }
    int wl = (int)strlen("Local Address:Port"), wp = (int)strlen("Peer Address:Port");
    for (int i = 0; i < nr; i++) {
        int l = (int)strlen(rows[i].local), p = (int)strlen(rows[i].peer);
        if (l > wl)
            wl = l;
        if (p > wp)
            wp = p;
    }
    if (header) {
        if (both)
            printf("%-6s", "Netid");
        printf("%-10s %-6s %-6s %*s %-*s Process\n", "State", "Recv-Q", "Send-Q", wl, "Local Address:Port", wp,
               "Peer Address:Port");
    }
    for (int i = 0; i < nr; i++) {
        if (both)
            printf("%-6s", rows[i].net);
        printf("%-10s %-6u %-6u %*s %-*s\n", rows[i].state, rows[i].rq, rows[i].sq, wl, rows[i].local, wp, rows[i].peer);
    }
    return 0;
}
