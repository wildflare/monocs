// 端末につながったプログラムとして見えるものを調べる（ssh -t の行・Linux の pty で同じ出力になる。ttyrun.py・ttysvc.c が動かす）
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>

static volatile sig_atomic_t winch, intr;
static void on_winch(int s) { (void)s; winch = 1; }
static void on_int(int s) { (void)s; intr = 1; }

static void size(const char *when)
{
    struct winsize w = {0};
    int r = ioctl(1, TIOCGWINSZ, &w);
    printf("P: size %s: %d %dx%d\n", when, r, w.ws_row, w.ws_col);
}

static void show(const char *what, int want)
{
    unsigned char b[256];
    int n = 0;
    do {
        int r = (int)read(0, b + n, sizeof b - (size_t)n);
        if (r <= 0)
            break;
        n += r;
    } while (n < want);
    printf("P: %s:", what);
    for (int i = 0; i < n; i++)
        printf(" %02x", b[i]);
    printf("\n");
}

int main(void)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    struct termios t, old;
    printf("P: isatty %d %d %d\n", isatty(0), isatty(1), isatty(2));
    int r = tcgetattr(0, &t);
    old = t;
    printf("P: tcgetattr %d cs8 %d istrip %d icanon %d\n", r, (t.c_cflag & CSIZE) == CS8, !!(t.c_iflag & ISTRIP),
           !!(t.c_lflag & ICANON));
    size("at start");
    printf("P: ready line\n");
    show("line", 1);                    // 1 行ずつ: 日本語を Backspace で 1 文字ずつ消せる
    t.c_lflag &= ~(tcflag_t)(ICANON | ECHO | ISIG);
    t.c_iflag &= ~(tcflag_t)(ICRNL | IXON);
    tcsetattr(0, TCSANOW, &t);
    printf("P: ready raw\n");
    show("raw", 6);                     // 1 文字ずつ: 8 ビットのまま、Ctrl-C・Ctrl-S もキー
    tcsetattr(0, TCSANOW, &old);
    signal(SIGWINCH, on_winch);
    printf("P: ready size\n");
    for (int i = 0; i < 100 && !winch; i++)
        usleep(50000);
    printf("P: winch %d\n", (int)winch);
    size("after");
    signal(SIGINT, on_int);
    printf("P: ready int\n");
    for (int i = 0; i < 100 && !intr; i++)
        usleep(50000);
    printf("P: sigint %d\n", (int)intr);    // Ctrl-C の前に打ったものは捨てられる
    printf("P: ready last\n");
    show("last", 1);
    fprintf(stderr, "P: done\n");
    return 7;
}
