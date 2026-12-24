// Wi-Fi の止まりの測定（stall.py の STREAM）の送り手: つないだ相手へ、約 300KB/s で送り続けるサービス。
// ssh で出力を流し続けたときと同じ向き・同じくらいの量。シェルを使わないので、測っている間も実機を使える
//   svc start /root/stream.c        止める: svc stop stream
// Linux ではふつうのプログラム（比べる用。compare.py）: gcc -O2 -o stream stream.c && ./stream
#define _GNU_SOURCE             // accept4
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define PORT 5001
#define CHUNK 3000              // 10ms ごと

static int ls = -1, fd = -1;
static size_t left;
static long long next;
static char data[CHUNK];

static long long now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000LL + t.tv_nsec / 1000000;
}

int service_start(int argc, char **argv)
{
    (void)argc, (void)argv;
    memset(data, 'x', sizeof data);
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons(PORT)};
    ls = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK, 0);
    return ls < 0 || bind(ls, (struct sockaddr *)&a, sizeof a) || listen(ls, 1);
}

int service_poll(void)
{
    if (fd < 0) {
        fd = accept4(ls, NULL, NULL, SOCK_NONBLOCK);
        if (fd < 0)
            return 0;
        next = now_ms();
        left = 0;
    }
    if (!left) {
        long long t = now_ms();
        if (t < next)
            return 0;
        next = t > next + 100 ? t : next + 10;      // 止まった後に、まとめて取り返さない
        left = CHUNK;
    }
    ssize_t n = send(fd, data, left, MSG_NOSIGNAL);
    if (n > 0)
        left -= (size_t)n;
    else if (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK)
        close(fd), fd = -1;
    return n > 0;
}

#ifndef __MONOCS__
int main(void)
{
    if (service_start(0, NULL))
        return 1;
    for (;;)
        if (!service_poll())
            usleep(1000);
}
#endif
