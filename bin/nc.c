// nc [-l] [-k] [-u] [-v] [-n] [-z] [-N] [-q SECS] [-w SECS] [-p PORT] [HOST] PORT: TCP・UDP でつなぐ・待ち受けて、
// 標準入力を送り、届いたものを標準出力に出す（Debian の netcat-openbsd と同じ書き方。2026-11-27）。
//   nc HOST PORT          つなぐ          nc -l PORT（-l -p PORT も）  待ち受ける（-k で続けて受ける）
//   nc -z [-v] HOST PORT[-PORT]  つながるかだけ調べる
//   -N: 標準入力が終わったら送る向きを閉じる（shutdown）、-q SECS: 標準入力が終わって SECS 秒たったら終わる
//   -w SECS: つなぐ・何も来ないときの時間切れ
#define _GNU_SOURCE
#include <errno.h>
#include <netdb.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/ioctl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

static bool verbose, udp, zero, listen_mode, keep, shut_eof;
static long quit_after = -1, timeout_s = -1;

static long long now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (long long)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

static int connect_to(const char *host, const char *port, bool quiet)
{
    struct addrinfo hints = {.ai_family = AF_INET, .ai_socktype = udp ? SOCK_DGRAM : SOCK_STREAM}, *res;
    int e = getaddrinfo(host, port, &hints, &res);
    if (e) {
        fprintf(stderr, "nc: getaddrinfo for host \"%s\" port %s: %s\n", host, port, gai_strerror(e));
        return -1;
    }
    int fd = socket(AF_INET, hints.ai_socktype | (timeout_s >= 0 && !udp ? SOCK_NONBLOCK : 0), 0);
    int r = connect(fd, res->ai_addr, res->ai_addrlen);
    if (r < 0 && errno == EINPROGRESS) {
        struct pollfd p = {.fd = fd, .events = POLLOUT};
        int err = 0;
        socklen_t el = sizeof err;
        if (poll(&p, 1, (int)(timeout_s * 1000)) <= 0) {
            err = ETIMEDOUT;
        } else {
            getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &el);
        }
        if (err) {
            errno = err;
            r = -1;
        } else {
            r = 0;
        }
    }
    if (r < 0) {
        if (!quiet || verbose)
            fprintf(stderr, "nc: connect to %s port %s (%s) failed: %s\n", host, port, udp ? "udp" : "tcp",
                    strerror(errno));
        close(fd);
        freeaddrinfo(res);
        return -1;
    }
    freeaddrinfo(res);
    if (timeout_s >= 0 && !udp) {
        int one = 0;
        ioctl(fd, FIONBIO, &one);
    }
    return fd;
}

// fd と標準入出力の間で写す（UDP の待ち受けは、最初に届いた相手に送る）
static int relay(int fd, struct sockaddr_in *peer)
{
    bool in_open = true;
    long long eof_at = -1, last = now_ms();
    char buf[16384];
    for (;;) {
        struct pollfd p[2] = {{.fd = fd, .events = POLLIN}, {.fd = 0, .events = POLLIN}};
        int np = in_open ? 2 : 1;
        int wait = 1000;
        if (eof_at >= 0 && quit_after >= 0) {
            long long left = eof_at + quit_after * 1000 - now_ms();
            if (left <= 0)
                return 0;
            wait = (int)left;
        }
        int r = poll(p, (nfds_t)np, wait);
        if (r < 0) {
            if (errno == EINTR)
                continue;
            return 1;
        }
        if (r == 0) {
            if (timeout_s >= 0 && now_ms() - last >= timeout_s * 1000)
                return 0;
            continue;
        }
        if (p[0].revents & (POLLIN | POLLHUP | POLLERR)) {
            struct sockaddr_in from;
            socklen_t fl = sizeof from;
            ssize_t n = udp ? recvfrom(fd, buf, sizeof buf, 0, (struct sockaddr *)&from, &fl) : read(fd, buf, sizeof buf);
            if (n <= 0)
                return 0;   // 相手が閉じた
            if (udp && peer && peer->sin_port == 0)
                *peer = from;
            fwrite(buf, 1, (size_t)n, stdout);
            fflush(stdout);
            last = now_ms();
        }
        if (np == 2 && (p[1].revents & (POLLIN | POLLHUP))) {
            ssize_t n = read(0, buf, sizeof buf);
            if (n <= 0) {
                in_open = false;
                eof_at = now_ms();
                if (shut_eof && !udp)
                    shutdown(fd, SHUT_WR);
                if (quit_after == 0)
                    return 0;
                continue;
            }
            ssize_t w = udp && peer ? sendto(fd, buf, (size_t)n, 0, (struct sockaddr *)peer, sizeof *peer)
                                    : write(fd, buf, (size_t)n);
            if (w < 0)
                return 1;
            last = now_ms();
        }
    }
}

static void usage(void)
{
    fprintf(stderr, "usage: nc [-46CDdFhklNnrStUuvZz] [-I length] [-i interval] [-M ttl]\n"
                    "\t  [-m minttl] [-O length] [-P proxy_username] [-p source_port]\n"
                    "\t  [-q seconds] [-s sourceaddr] [-T keyword] [-V rtable] [-W recvlimit]\n"
                    "\t  [-w timeout] [-X proxy_protocol] [-x proxy_address[:port]]\n"
                    "\t  [destination] [port]\n");
    exit(1);
}

int main(int argc, char **argv)
{
    const char *lport = nullptr;
    int c;
    while ((c = getopt(argc, argv, "46klNnuvzq:w:p:s:")) != -1) {
        switch (c) {
        case 'k': keep = true; break;
        case 'l': listen_mode = true; break;
        case 'N': shut_eof = true; break;
        case 'u': udp = true; break;
        case 'v': verbose = true; break;
        case 'z': zero = true; break;
        case 'q': quit_after = atol(optarg); break;
        case 'w': timeout_s = atol(optarg); break;
        case 'p': lport = optarg; break;
        case '4': case '6': case 'n': case 's': break;
        default: usage();
        }
    }
    int rest = argc - optind;
    if (listen_mode) {
        const char *port = lport ? lport : rest >= 1 ? argv[argc - 1] : nullptr;
        if (!port)
            usage();
        int fd = socket(AF_INET, udp ? SOCK_DGRAM : SOCK_STREAM, 0);
        int one = 1;
        setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
        struct sockaddr_in sa = {.sin_family = AF_INET, .sin_port = htons((uint16_t)atoi(port))};
        if (bind(fd, (struct sockaddr *)&sa, sizeof sa) < 0) {
            fprintf(stderr, "nc: Address already in use\n");
            return 1;
        }
        if (udp) {
            struct sockaddr_in peer = {0};
            return relay(fd, &peer);
        }
        listen(fd, 4);
        if (verbose)
            fprintf(stderr, "Listening on 0.0.0.0 %s\n", port);
        do {
            struct sockaddr_in from;
            socklen_t fl = sizeof from;
            int cfd = accept(fd, (struct sockaddr *)&from, &fl);
            if (cfd < 0)
                return 1;
            if (verbose) {
                char ip[16];
                inet_ntop(AF_INET, &from.sin_addr, ip, sizeof ip);
                fprintf(stderr, "Connection received on %s %d\n", ip, ntohs(from.sin_port));
            }
            relay(cfd, nullptr);
            close(cfd);
        } while (keep);
        return 0;
    }
    if (rest != 2)
        usage();
    const char *host = argv[optind], *port = argv[optind + 1];
    if (zero) {
        // ポートの範囲（20-25）も
        long lo = atol(port), hi = lo;
        const char *dash = strchr(port, '-');
        if (dash)
            hi = atol(dash + 1);
        int status = 1;
        for (long p = lo; p <= hi; p++) {
            char ps[16];
            snprintf(ps, sizeof ps, "%ld", p);
            int fd = connect_to(host, ps, true);
            if (fd >= 0) {
                if (verbose)
                    fprintf(stderr, "Connection to %s %ld port [%s/*] succeeded!\n", host, p, udp ? "udp" : "tcp");
                close(fd);
                status = 0;
            }
        }
        return status;
    }
    int fd = connect_to(host, port, false);
    if (fd < 0)
        return 1;
    if (verbose)
        fprintf(stderr, "Connection to %s %s port [%s/*] succeeded!\n", host, port, udp ? "udp" : "tcp");
    struct addrinfo hints = {.ai_family = AF_INET, .ai_socktype = SOCK_DGRAM}, *res;
    struct sockaddr_in peer = {0};
    if (udp && getaddrinfo(host, port, &hints, &res) == 0) {
        peer = *(struct sockaddr_in *)res->ai_addr;
        freeaddrinfo(res);
    }
    int r = relay(fd, udp ? &peer : nullptr);
    close(fd);
    return r;
}
