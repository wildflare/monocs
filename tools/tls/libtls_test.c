// libtls と同じ形の関数（lib/tls/libtls.c）を試す小さなクライアント（2026-12-13）。Linux と Monocs の両方で動く。
//   libtls_test [-k] [-n] [-c CERT -K KEY] [-C CAFILE] [-s NAME] HOST PORT REQUEST
//     -C 認証局のファイル、-s 証明書で確かめる名前（既定は HOST）
//     REQUEST の中の \r・\n は CR・LF、終わりに CR LF を足す
//     -k 証明書を確かめない（Gemini と同じ。noverifycert・name・time）、-n 待つ形の fd で（既定は待たない形と poll）
// 出力: 版・相手の証明書の SHA-256・答えの最初の行・受けたバイト数
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>
#include <tls.h>

static int wait_for(int fd, int want)
{
    struct pollfd p = {fd, want == TLS_WANT_POLLIN ? POLLIN : POLLOUT, 0};
    return poll(&p, 1, 15000) == 1 ? 0 : -1;
}

int main(int argc, char **argv)
{
    bool insecure = false, blocking = false;
    const char *cert = NULL, *key = NULL, *ca = NULL, *name = NULL;
    int ch;
    while ((ch = getopt(argc, argv, "knc:K:C:s:")) != -1) {
        switch (ch) {
        case 'k': insecure = true; break;
        case 'n': blocking = true; break;
        case 'c': cert = optarg; break;
        case 'K': key = optarg; break;
        case 'C': ca = optarg; break;
        case 's': name = optarg; break;
        default: return 2;
        }
    }
    if (argc - optind != 3) {
        fprintf(stderr, "usage: libtls_test [-k] [-n] [-c CERT -K KEY] HOST PORT REQUEST\n");
        return 2;
    }
    const char *host = argv[optind], *port = argv[optind + 1], *req = argv[optind + 2];
    struct addrinfo hints = {0}, *res;
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(host, port, &hints, &res) != 0) {
        printf("getaddrinfo failed\n");
        return 1;
    }
    int s = socket(res->ai_family, res->ai_socktype, 0);
    if (connect(s, res->ai_addr, res->ai_addrlen) == -1) {
        printf("connect: %s\n", strerror(errno));
        return 1;
    }
    freeaddrinfo(res);
    if (!blocking)
        fcntl(s, F_SETFL, fcntl(s, F_GETFL) | O_NONBLOCK);

    struct tls_config *conf = tls_config_new();
    if (insecure) {
        tls_config_insecure_noverifycert(conf);
        tls_config_insecure_noverifyname(conf);
        tls_config_insecure_noverifytime(conf);
    }
    if (ca && tls_config_set_ca_file(conf, ca) == -1) {
        printf("ca file: %s\n", tls_config_error(conf));
        return 1;
    }
    if (cert) {
        size_t cl, kl;
        uint8_t *cm = tls_load_file(cert, &cl, NULL), *km = tls_load_file(key, &kl, NULL);
        if (!cm || !km || tls_config_set_keypair_mem(conf, cm, cl, km, kl) == -1) {
            printf("keypair: %s\n", tls_config_error(conf) ? tls_config_error(conf) : strerror(errno));
            return 1;
        }
        tls_unload_file(cm, cl);
        tls_unload_file(km, kl);
    }
    struct tls *t = tls_client();
    if (tls_configure(t, conf) == -1) {
        printf("configure: %s\n", tls_error(t));
        return 1;
    }
    tls_config_free(conf);
    if (tls_connect_socket(t, s, name ? name : host) == -1) {
        printf("connect_socket: %s\n", tls_error(t));
        return 1;
    }
    int r, waits = 0;
    while ((r = tls_handshake(t)) == TLS_WANT_POLLIN || r == TLS_WANT_POLLOUT) {
        waits++;
        if (wait_for(s, r) == -1) {
            printf("handshake timed out\n");
            return 1;
        }
    }
    if (r == -1) {
        printf("handshake: %s\n", tls_error(t));
        return 1;
    }
    printf("version: %s\n", tls_conn_version(t));
    printf("cert: %s\n", tls_peer_cert_hash(t));
    // 要求: 終わりに CR LF を足す。中の \r・\n（2 文字）は CR・LF にする
    size_t len = 0, off = 0;
    char *rq = malloc(strlen(req) + 3);
    for (const char *q = req; *q; q++) {
        if (q[0] == '\\' && (q[1] == 'r' || q[1] == 'n')) {
            rq[len++] = *++q == 'r' ? '\r' : '\n';
            continue;
        }
        rq[len++] = *q;
    }
    rq[len++] = '\r';
    rq[len++] = '\n';
    while (off < len) {
        ssize_t w = tls_write(t, rq + off, len - off);
        if (w == TLS_WANT_POLLIN || w == TLS_WANT_POLLOUT) {
            wait_for(s, (int)w);
            continue;
        }
        if (w < 0) {
            printf("write: %s\n", tls_error(t));
            return 1;
        }
        off += (size_t)w;
    }
    char buf[4096], first[256] = "";
    size_t total = 0;
    for (;;) {
        ssize_t n = tls_read(t, buf, sizeof buf);
        if (n == TLS_WANT_POLLIN || n == TLS_WANT_POLLOUT) {
            if (wait_for(s, (int)n) == -1) {
                printf("read timed out\n");
                break;
            }
            continue;
        }
        if (n < 0) {
            printf("read: %s\n", tls_error(t));
            return 1;
        }
        if (n == 0)
            break;
        if (!total) {
            size_t k = 0;
            while (k < (size_t)n && k < sizeof first - 1 && buf[k] != '\r' && buf[k] != '\n')
                k++;
            memcpy(first, buf, k);
            first[k] = 0;
        }
        total += (size_t)n;
    }
    printf("reply: %s\n", first);
    printf("bytes: %zu\n", total);
    while ((r = tls_close(t)) == TLS_WANT_POLLOUT)
        wait_for(s, r);
    tls_free(t);
    close(s);
    return 0;
}
