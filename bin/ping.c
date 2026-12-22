// ping: 相手に ICMP の echo を送り、応答と往復の時間を出す（Linux の iputils の ping と同じ書き方と出力の形。
// 2026-11-27）。Linux と同じ ping のソケット（socket(AF_INET, SOCK_DGRAM, IPPROTO_ICMP)）と recvmsg の TTL を使う。
//   ping [-c COUNT] [-i INTERVAL] [-W TIMEOUT] [-w DEADLINE] [-s SIZE] [-t TTL] [-q] [-n] [-4|-6] HOST
// Ctrl-C で止めると、それまでの数を出して終わる。終了の値は Linux と同じ（応答があれば 0、なければ 1、ほかの誤り 2）。
// Linux と違うところ: 名前の逆引きはしない（応答の行はいつもアドレス。-n と同じ）。
// IPv6 は 2026-12-22 から（AF_INET6 の IPPROTO_ICMPV6）
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <errno.h>
#include <math.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/ip_icmp.h>
#include <netinet/icmp6.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define SEND_TIMES 1024     // 送った時刻を覚える数（番号の下の桁で引く）

static volatile sig_atomic_t interrupted;
static void on_sigint(int sig)
{
    (void)sig;
    interrupted = 1;
}

static double now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec * 1000.0 + (double)t.tv_nsec / 1e6;
}

static void usage(void)
{
    fprintf(stderr, "\nUsage\n  ping [options] <destination>\n\nOptions:\n"
                    "  <destination>      DNS name or IP address\n"
                    "  -4, -6             use IPv4 or IPv6\n"
                    "  -c <count>         stop after <count> replies\n"
                    "  -i <interval>      seconds between sending each packet\n"
                    "  -n                 no dns name resolution\n"
                    "  -q                 quiet output\n"
                    "  -s <size>          use <size> as number of data bytes to be sent\n"
                    "  -t <ttl>           define time to live\n"
                    "  -W <timeout>       time to wait for response\n"
                    "  -w <deadline>      reply wait <deadline> in seconds\n");
    exit(2);
}

// iputils と同じ桁: 1ms より短ければ小数 3 桁、10ms より短ければ 2 桁、100ms より短ければ 1 桁、それより長ければ 0 桁
static void print_time(double ms)
{
    if (ms < 1)
        printf("%.3f", ms);
    else if (ms < 10)
        printf("%.2f", ms);
    else if (ms < 100)
        printf("%.1f", ms);
    else
        printf("%.0f", ms);
}

static double arg_num(const char *s, const char *what)
{
    char *end;
    errno = 0;
    double v = strtod(s, &end);
    if (errno || end == s || *end || v < 0) {
        fprintf(stderr, "ping: invalid %s: '%s'\n", what, s);
        exit(2);
    }
    return v;
}

int main(int argc, char **argv)
{
    long count = -1, size = 56;
    double interval = 1.0, timeout = 10.0, deadline = -1;
    int ttl = 0, family = AF_UNSPEC;
    bool quiet = false;
    int c;
    while ((c = getopt(argc, argv, "c:i:W:w:s:t:qn46h")) != -1) {
        switch (c) {
        case 'c': count = (long)arg_num(optarg, "argument"); if (count < 1) usage(); break;
        case 'i': interval = arg_num(optarg, "argument"); break;
        case 'W': timeout = arg_num(optarg, "timeout"); break;
        case 'w': deadline = arg_num(optarg, "argument"); break;
        case 's': size = (long)arg_num(optarg, "argument"); if (size > 1464) size = 1464; break;
        case 't': ttl = (int)arg_num(optarg, "argument"); if (ttl < 1 || ttl > 255) usage(); break;
        case 'q': quiet = true; break;
        case 'n': break;
        case '4': family = AF_INET; break;
        case '6': family = AF_INET6; break;
        default: usage();
        }
    }
    if (optind + 1 != argc)
        usage();
    const char *host = argv[optind];

    struct addrinfo hints = {.ai_family = family, .ai_flags = AI_ADDRCONFIG, .ai_socktype = SOCK_DGRAM}, *res;
    int gai = getaddrinfo(host, nullptr, &hints, &res);
    if (gai) {
        fprintf(stderr, "ping: %s: %s\n", host, gai_strerror(gai));
        return 2;
    }
    struct sockaddr_storage to = {0};
    socklen_t tolen = res->ai_addrlen;
    bool v6 = res->ai_family == AF_INET6;
    memcpy(&to, res->ai_addr, tolen);
    freeaddrinfo(res);
    char ip[NI_MAXHOST];    // リンクローカルなら %口 も付く
    getnameinfo((struct sockaddr *)&to, tolen, ip, sizeof ip, nullptr, 0, NI_NUMERICHOST);

    int fd = socket(v6 ? AF_INET6 : AF_INET, SOCK_DGRAM, v6 ? IPPROTO_ICMPV6 : IPPROTO_ICMP);
    if (fd < 0) {
        fprintf(stderr, "ping: socket: %s\n", strerror(errno));
        return 2;
    }
    int on = 1;
    if (v6)
        setsockopt(fd, IPPROTO_IPV6, IPV6_RECVHOPLIMIT, &on, sizeof on);
    else
        setsockopt(fd, IPPROTO_IP, IP_RECVTTL, &on, sizeof on);
    if (ttl && v6)
        setsockopt(fd, IPPROTO_IPV6, IPV6_UNICAST_HOPS, &ttl, sizeof ttl);
    else if (ttl)
        setsockopt(fd, IPPROTO_IP, IP_TTL, &ttl, sizeof ttl);

    struct sigaction sa = {.sa_handler = on_sigint};  // SA_RESTART なし: poll が EINTR で戻る
    sigaction(SIGINT, &sa, nullptr);

    if (v6)
        printf("PING %s (%s) %ld data bytes\n", host, ip, size);
    else
        printf("PING %s (%s) %ld(%ld) bytes of data.\n", host, ip, size, size + 28);
    fflush(stdout);

    static double sent_at[SEND_TIMES];
    unsigned char pkt[8 + 1464], buf[8 + 1500];
    long ntx = 0, nrx = 0;
    double tmin = 0, tmax = 0, tsum = 0, tsum2 = 0;
    double start = now_ms(), next = start;
    double last_tx = start, last_rx = 0;
    bool done_sending = false;
    while (!interrupted) {
        double t = now_ms();
        if (deadline >= 0 && t - start >= deadline * 1000)
            break;
        if (!done_sending && t >= next) {
            memset(pkt, 0, sizeof pkt);
            struct icmphdr *h = (struct icmphdr *)pkt;     // echo は ICMPv6 も同じ並び
            h->type = v6 ? ICMP6_ECHO_REQUEST : ICMP_ECHO;
            h->un.echo.sequence = htons((uint16_t)(ntx + 1));
            for (long k = 0; k < size; k++)
                pkt[8 + k] = (unsigned char)k;
            sent_at[(ntx + 1) % SEND_TIMES] = t;
            if (sendto(fd, pkt, (size_t)(8 + size), 0, (struct sockaddr *)&to, tolen) < 0 && !quiet)
                printf("ping: sendmsg: %s\n", strerror(errno));
            ntx++;
            last_tx = t;
            next = t + interval * 1000;
            if (count > 0 && ntx >= count)
                done_sending = true;
        }
        if (count > 0 && nrx >= count)
            break;
        if (done_sending && t - last_tx >= timeout * 1000)
            break;
        double until = done_sending ? last_tx + timeout * 1000 : next;
        if (deadline >= 0 && start + deadline * 1000 < until)
            until = start + deadline * 1000;
        int wait = (int)(until - now_ms());
        struct pollfd p = {.fd = fd, .events = POLLIN};
        if (poll(&p, 1, wait > 0 ? wait : 0) <= 0)
            continue;
        struct sockaddr_storage from = {0};
        char ctl[64];
        struct iovec iov = {buf, sizeof buf};
        struct msghdr m = {.msg_name = &from, .msg_namelen = sizeof from, .msg_iov = &iov, .msg_iovlen = 1,
                           .msg_control = ctl, .msg_controllen = sizeof ctl};
        ssize_t n = recvmsg(fd, &m, MSG_DONTWAIT);
        if (n < 8)
            continue;
        double rt = now_ms();
        int rttl = -1;
        for (struct cmsghdr *cm = CMSG_FIRSTHDR(&m); cm; cm = CMSG_NXTHDR(&m, cm))
            if ((cm->cmsg_level == SOL_IP && cm->cmsg_type == IP_TTL) ||
                (cm->cmsg_level == IPPROTO_IPV6 && cm->cmsg_type == IPV6_HOPLIMIT))
                memcpy(&rttl, CMSG_DATA(cm), sizeof rttl);
        const struct icmphdr *r = (const struct icmphdr *)buf;
        if (r->type != (v6 ? ICMP6_ECHO_REPLY : ICMP_ECHOREPLY))
            continue;
        long seq = ntohs(r->un.echo.sequence);
        if (seq < 1 || seq > ntx || ntx - seq >= SEND_TIMES)
            continue;
        double ms = rt - sent_at[seq % SEND_TIMES];
        nrx++;
        last_rx = rt;
        tsum += ms;
        tsum2 += ms * ms;
        if (nrx == 1 || ms < tmin)
            tmin = ms;
        if (ms > tmax)
            tmax = ms;
        if (!quiet) {
            char fip[NI_MAXHOST] = "";
            getnameinfo((struct sockaddr *)&from, m.msg_namelen, fip, sizeof fip, nullptr, 0, NI_NUMERICHOST);
            printf("%zd bytes from %s: icmp_seq=%ld", n, fip, seq);
            if (rttl >= 0)
                printf(" ttl=%d", rttl);
            printf(" time=");
            print_time(ms);
            printf(" ms\n");
            fflush(stdout);
        }
    }
    // iputils と同じく、最初に送ってから最後に送った（その後に応答が届けば、そこまでの）時間
    double total = (last_rx > last_tx ? last_rx : last_tx) - start;
    printf("\n--- %s ping statistics ---\n", host);
    printf("%ld packets transmitted, %ld received, %g%% packet loss, time %.0fms\n", ntx, nrx,
           ntx ? (double)(ntx - nrx) * 100.0 / (double)ntx : 0.0, total);
    if (nrx) {
        double avg = tsum / (double)nrx, var = tsum2 / (double)nrx - avg * avg;
        printf("rtt min/avg/max/mdev = %.3f/%.3f/%.3f/%.3f ms\n", tmin, avg, tmax, var > 0 ? sqrt(var) : 0.0);
    }
    close(fd);
    return nrx ? 0 : 1;
}
