// tcpdump の試験のサービス（run.sh）: 0.1 秒ごとに 127.0.0.1 のポート 6001 へ UDP を送る
#include <monocs.h>
#include <arpa/inet.h>
#include <sys/socket.h>
#include <time.h>

static int fd, rx;
static long last;
static struct sockaddr_in to;

int service_start(int argc, char **argv)
{
    (void)argc, (void)argv;
    to = (struct sockaddr_in){.sin_family = AF_INET, .sin_port = htons(6001), .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    fd = socket(AF_INET, SOCK_DGRAM, 0);
    rx = socket(AF_INET, SOCK_DGRAM, 0);
    return bind(rx, (struct sockaddr *)&to, sizeof to);
}

int service_poll(void)
{
    struct timespec t;
    char buf[20];
    clock_gettime(CLOCK_MONOTONIC, &t);
    long now = t.tv_sec * 10 + t.tv_nsec / 100000000;
    if (now == last)
        return 0;
    last = now;
    recv(rx, buf, sizeof buf, MSG_DONTWAIT);
    sendto(fd, "0123456789", 10, 0, (struct sockaddr *)&to, sizeof to);
    return 1;
}
