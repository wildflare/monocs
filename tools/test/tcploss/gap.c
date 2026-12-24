// TCP で流し続け、受ける側でデータが来なかった区間を測る（tools/test/tcploss。同じプログラムの中で 127.0.0.1 に）
//   ./gap [KB/s（0 = できるだけ速く） [秒]]
// そのままでは 1 つも落ちない。続けて落ちたときの送り直し（os/net/tcp_api.c の tcp_api_hook_in）を確かめるときは、
// os/net/net_lock.c の loop_poll を一時的に書き換えて、1000 バイトより大きい TCP のパケットを 300 個に 2〜4 個続けて
// 捨てる。loop_dup_ack も外すこと（重なった ACK を捨てるので、送り直しの合図が消える）。2026-12-24 の QEMU で、
// 4 個ずつ落として: 直す前 900KB/s・0.2 秒以上の止まり 16 回、後 2,474KB/s・0 回
// 途切れからの戻り（tcp_loss_timer）を確かめるときは、同じ所で、TCP を決まった時間だけ全部捨てる。2026-12-25 の QEMU で、
// 300KB/s のとき: 1.5 秒の途切れで止まり 2.0〜2.3 → 約 1.5 秒、3 秒で 4.9 → 3.2 秒、10 秒はどちらも約 10 秒
#include <arpa/inet.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

static int rate, port = 7171;
static double secs = 10;

static double now(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec + t.tv_nsec / 1e9;
}

static void *sender(void *arg)
{
    int s = accept(*(int *)arg, NULL, NULL);
    static char b[3000];
    double t0 = now();
    long sent = 0;
    while (now() - t0 < secs) {
        for (int i = 0; i < 3000; i++)
            b[i] = (char)((sent + i) % 251);
        long n = send(s, b, 3000, 0);
        if (n <= 0)
            break;
        sent += n;
        if (rate)
            while ((double)sent / (rate * 1024.0) > now() - t0)
                usleep(2000);
    }
    close(s);
    return NULL;
}

int main(int argc, char **argv)
{
    rate = argc > 1 ? atoi(argv[1]) : 300;
    if (argc > 2)
        secs = atof(argv[2]);
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons(port), .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    int l = socket(AF_INET, SOCK_STREAM, 0), one = 1, c = socket(AF_INET, SOCK_STREAM, 0);
    setsockopt(l, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    bind(l, (struct sockaddr *)&a, sizeof a);
    listen(l, 1);
    pthread_t t;
    pthread_create(&t, NULL, sender, &l);
    connect(c, (struct sockaddr *)&a, sizeof a);
    static char b[65536];
    double t0 = now(), last = t0, worst = 0;
    long got = 0, n;
    int gaps = 0, bad = 0;
    while ((n = recv(c, b, sizeof b, 0)) > 0) {
        for (long i = 0; i < n; i++)
            bad += b[i] != (char)((got + i) % 251);
        got += n;
        double d = now() - last;
        last += d;
        gaps += d > 0.2;
        if (d > worst)
            worst = d;
    }
    pthread_join(t, NULL);
    printf("%ld KB in %.1f s (%.0f KB/s), gaps over 0.2 s: %d, longest %.2f s, bad bytes %d\n", got / 1024, last - t0,
           got / 1024.0 / (last - t0), gaps, worst, bad);
    return bad != 0;
}
