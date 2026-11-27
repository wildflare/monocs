// ss [-t] [-u] [-l] [-a] [-n] [-H] [-4]: TCP・UDP の接続と待ち受け（iproute2 の ss と同じ書き方と出力の形。2026-11-27）。
// 既定は TCP の接続（待ち受けを除く）。-l は待ち受けだけ、-a は両方。-u は UDP（つなぎ先のないものは UNCONN）。
// -n がなければ、よく使うポートは名前で出す（getservbyport）。-p（プロセス）は Monocs にプロセスがないので出さない。
// 中身は OS の monocs_netconn_list（lwIP の一覧）
#define _GNU_SOURCE
#include <monocs.h>
#include <arpa/inet.h>
#include <getopt.h>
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

static void addr_port(char *buf, size_t size, uint32_t a, uint16_t port, int proto, bool any_port)
{
    char ip[16] = "*";
    if (a) {
        struct in_addr in = {.s_addr = a};
        inet_ntop(AF_INET, &in, ip, sizeof ip);
    }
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
    bool tcp = false, udp = false, listening = false, all = false, header = true;
    int c;
    while ((c = getopt_long(argc, argv, "tulanHp4e", longs, nullptr)) != -1) {
        switch (c) {
        case 't': tcp = true; break;
        case 'u': udp = true; break;
        case 'l': listening = true; break;
        case 'a': all = true; break;
        case 'n': numeric = true; break;
        case 'H': header = false; break;
        case 'p': case '4': case 'e': break;
        default: fprintf(stderr, "Usage: ss [ OPTIONS ]\n"); return 1;
        }
    }
    if (!tcp && !udp)
        tcp = udp = true;
    static monocs_netconn conns[MAXC];
    int n = monocs_netconn_list(conns, MAXC);
    // 先に文字にして、欄の幅をそろえる
    struct {
        const char *net, *state;
        unsigned rq, sq;
        char local[40], peer[40];
    } rows[MAXC];
    int nr = 0;
    bool both = tcp && udp;
    for (int i = 0; i < n; i++) {
        monocs_netconn *k = &conns[i];
        bool is_tcp = k->proto == 6;
        if ((is_tcp && !tcp) || (!is_tcp && !udp))
            continue;
        bool listen = is_tcp ? k->state == MONOCS_TCP_LISTEN : k->raddr == 0;
        if (!all && listening != listen)
            continue;
        if (is_tcp && k->state == MONOCS_TCP_CLOSED)
            continue;
        rows[nr].net = is_tcp ? "tcp" : "udp";
        rows[nr].state = state_name(k->proto, !is_tcp && k->raddr ? MONOCS_TCP_ESTABLISHED : k->state);
        rows[nr].rq = k->recvq;
        rows[nr].sq = k->sendq;
        addr_port(rows[nr].local, sizeof rows[nr].local, k->laddr, k->lport, k->proto, false);
        addr_port(rows[nr].peer, sizeof rows[nr].peer, k->raddr, k->rport, k->proto, listen);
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
