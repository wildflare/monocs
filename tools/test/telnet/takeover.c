#define _GNU_SOURCE
// telnet の画面を、別の telnet が引き継ぐ（services/telnetd.c）。Monocs の中から 127.0.0.1 の telnet につなぐので、
// 1 つのプログラムで、コンソールのアプリ（自分）と、いくつもの telnet の両方になる
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>

static int bad;
static void check(const char *name, int ok)
{
    fprintf(stderr, "%s: %s\n", ok ? "ok" : "NG", name);
    bad += !ok;
}

static int dial(void)
{
    int s = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons(23), .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    if (connect(s, (struct sockaddr *)&a, sizeof a) != 0)
        perror("connect");
    return s;
}

// want が届くまで読む（1 = 届いた、0 = 来ない、-1 = 相手が閉じた）
static int expect(int s, const char *want)
{
    static char b[65536];
    int n = 0;
    while (poll(&(struct pollfd){s, POLLIN, 0}, 1, 2000) > 0) {
        ssize_t k = read(s, b + n, sizeof b - 1 - n);
        if (k <= 0)
            return -1;
        n += k;
        if (want && memmem(b, n, want, strlen(want)))
            return 1;
        if (n > 60000)
            n = 0;
    }
    return 0;
}

static void naws(int s, int rows, int cols)
{
    unsigned char m[] = {255, 250, 31, 0, cols, 0, rows, 255, 240};
    if (write(s, m, sizeof m) < 0)
        perror("naws");
    usleep(600000);     // つないだ直後の 0.3 秒は、描き直させるために 1 行少なく答える（contap.c の FAKE_SIZE_US）
}
static int rows(void)
{
    struct winsize w = {0};
    ioctl(0, TIOCGWINSZ, &w);
    fprintf(stderr, "rows %d\n", w.ws_row);
    return w.ws_row;
}
static void key(int s, const char *k) { if (write(s, k, strlen(k)) < 0) perror("write"); }

int main(void)
{
    struct termios old, t;
    tcgetattr(0, &old);
    t = old;
    t.c_lflag &= ~(ICANON | ECHO);
    tcsetattr(0, TCSANOW, &t);
    char b[64] = "";

    int a = dial();
    check("the first session gets the console", expect(a, "Monocs telnet") == 1);
    naws(a, 41, 100);
    check("its size", rows() == 41);
    printf("mark-1\n"); fflush(stdout);
    check("its output", expect(a, "mark-1") == 1);

    int c = dial(), d = dial(), e = dial();
    check("the second is asked", expect(c, "[y/N]") == 1);
    check("the third is asked too", expect(d, "[y/N]") == 1);
    check("the fourth is refused", expect(e, "too many telnet sessions") == 1);
    naws(c, 52, 101);
    check("a waiting session does not change the size", rows() == 41);
    key(d, "n");
    check("N closes only that one", expect(d, NULL) == -1);
    printf("mark-2\n"); fflush(stdout);
    check("the first still has the console", expect(a, "mark-2") == 1);

    key(c, "y\r");
    check("the first is told", expect(a, "another session took over") == 1);
    check("and closed", expect(a, NULL) == -1);
    usleep(600000);
    check("the size of the new one", rows() == 52);
    printf("mark-3\n"); fflush(stdout);
    check("the new one gets the output", expect(c, "mark-3") == 1);
    key(c, "hello");
    usleep(300000);
    ssize_t n = read(0, b, sizeof b - 1);
    check("and its keys reach the program (without the Enter of the answer)", n == 5 && !strcmp(b, "hello"));

    int f = dial();
    check("a place is free again", expect(f, "[y/N]") == 1);
    key(f, "y");
    check("taken over again", expect(c, "another session took over") == 1);
    close(f);
    usleep(300000);
    int g = dial();
    check("after closing, no question", expect(g, "Monocs telnet") == 1);
    close(g);
    tcsetattr(0, TCSANOW, &old);
    fprintf(stderr, "%s: telnet takeover\n", bad ? "NG" : "ok");
    return bad != 0;
}
