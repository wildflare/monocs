// tcpdump の試験の通信（tools/test/tcpdump/run.sh）: 127.0.0.1 の UDP 3 個（ポート 5353・6000）と、TCP で 5 バイトの往復
// （ポート 7070）。始める前に少し待つ（tcpdump が口を開くまで。同じプログラムの中のスレッドで pcap を開く形でも使う）
#include <arpa/inet.h>
#include <pcap/pcap.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

static struct sockaddr_in at(int port)
{
    return (struct sockaddr_in){.sin_family = AF_INET, .sin_port = htons(port), .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
}

static void *traffic(void *arg)
{
    (void)arg;
    struct sockaddr_in a = at(6000), b = at(7070);
    int u = socket(AF_INET, SOCK_DGRAM, 0), r = socket(AF_INET, SOCK_DGRAM, 0), one = 1;
    char buf[100];
    bind(r, (struct sockaddr *)&a, sizeof a);
    usleep(300000);
    for (int i = 0; i < 3; i++) {
        sendto(u, "hello-udp", (size_t)(5 + i), 0, (struct sockaddr *)&a, sizeof a);
        recv(r, buf, sizeof buf, 0);
    }
    int l = socket(AF_INET, SOCK_STREAM, 0), c = socket(AF_INET, SOCK_STREAM, 0);
    setsockopt(l, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    bind(l, (struct sockaddr *)&b, sizeof b);
    listen(l, 1);
    connect(c, (struct sockaddr *)&b, sizeof b);
    int s = accept(l, NULL, NULL);
    send(c, "hello", 5, 0);
    recv(s, buf, 5, MSG_WAITALL);
    send(s, "HELLO", 5, 0);
    recv(c, buf, 5, MSG_WAITALL);
    close(c), close(s), close(l), close(u), close(r);
    return NULL;
}

static int count(const char *filter, const char *save)
{
    char err[PCAP_ERRBUF_SIZE];
    struct bpf_program f;
    pcap_t *p = pcap_create("lo", err);
    pcap_set_snaplen(p, 65535);
    pcap_set_timeout(p, 100);
    if (pcap_activate(p) < 0 || pcap_compile(p, &f, filter, 1, PCAP_NETMASK_UNKNOWN) || pcap_setfilter(p, &f)) {
        printf("pcap: %s\n", pcap_geterr(p));
        return -1;
    }
    pcap_dumper_t *d = save ? pcap_dump_open(p, save) : NULL;
    pthread_t t;
    pthread_create(&t, NULL, traffic, NULL);
    int n = 0;
    struct timespec t0, now;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    do {
        struct pcap_pkthdr *h;
        const u_char *data;
        while (pcap_next_ex(p, &h, &data) == 1) {
            n++;
            if (d)
                pcap_dump((u_char *)d, h, data);
        }
        clock_gettime(CLOCK_MONOTONIC, &now);
    } while (now.tv_sec - t0.tv_sec < 2);
    pthread_join(t, NULL);
    if (d)
        pcap_dump_close(d);
    pcap_freecode(&f);
    pcap_close(p);
    return n;
}

int main(void)
{
    char err[PCAP_ERRBUF_SIZE];
    pcap_if_t *l;
    if (pcap_findalldevs(&l, err) == 0)
        for (; l; l = l->next)
            if (!strcmp(l->name, "lo") || !strcmp(l->name, "any"))
                printf("device %s loopback %d up %d\n", l->name, (l->flags & PCAP_IF_LOOPBACK) != 0, (l->flags & PCAP_IF_UP) != 0);
    pcap_t *p = pcap_create("nosuch0", err);
    printf("no device %d\n", pcap_activate(p) == PCAP_ERROR_NO_SUCH_DEVICE);
    pcap_close(p);
    printf("udp %d\n", count("udp port 6000", NULL));
    printf("syn %d\n", count("tcp[tcpflags] & tcp-syn != 0 and port 7070", NULL));
    printf("all %d\n", count("port 6000 or port 7070", "lo.pcap") >= 10);
    return 0;
}
