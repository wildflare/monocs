// シリアルの端末の大きさが変わったら SIGWINCH が届くか（os/kernel/term.c の term_poll）。届いた大きさと、打たれたキーを書く
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>

static volatile sig_atomic_t winch;
static void on(int s) { (void)s; winch = 1; }

int main(void)
{
    struct termios old, t;
    tcgetattr(0, &old);
    t = old;
    t.c_lflag &= ~(ICANON | ECHO);
    tcsetattr(0, TCSANOW, &t);
    signal(SIGWINCH, on);
    FILE *f = fopen("size.txt", "w");
    winch = 1;
    for (;;) {
        if (winch) {
            winch = 0;
            struct winsize w = {0};
            ioctl(0, TIOCGWINSZ, &w);
            fprintf(f, "size %d %d\n", w.ws_row, w.ws_col);
            printf("size %d %d\n", w.ws_row, w.ws_col);
            fflush(stdout);
        }
        if (poll(&(struct pollfd){0, POLLIN, 0}, 1, 10000) > 0) {
            unsigned char c;
            if (read(0, &c, 1) != 1 || c == 'q')
                break;
            fprintf(f, "key %02x\n", c);
        }
    }
    fclose(f);
    tcsetattr(0, TCSANOW, &old);
    printf("size-end\n");
}
