// 端末の入出力。Windows では、代わりに tools/mdv/win/tty.c を使う
#include "mdv.h"
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/ioctl.h>
#include <sys/select.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

static int key_fd = -1;
static struct termios saved;
static volatile sig_atomic_t resized;

bool tty_screen(void) { return isatty(1); }

bool tty_open(void)
{
    key_fd = isatty(0) ? 0 : open("/dev/tty", O_RDONLY);
    if (key_fd >= 0 && !tcgetattr(key_fd, &saved))
        return true;
    key_fd = -1;
    return false;
}

void tty_raw(bool on)
{
    struct termios t = saved;
    if (on) {
        t.c_lflag &= ~(ICANON | ECHO | ISIG);
        t.c_iflag &= ~(IXON | ICRNL);
        t.c_cc[VMIN] = 1;
        t.c_cc[VTIME] = 0;
    }
    tcsetattr(key_fd, on ? TCSANOW : TCSADRAIN, &t);
}

void tty_write(const char *s, size_t n)
{
    while (n > 0) {
        ssize_t k = write(1, s, n);
        if (k < 0 && errno != EINTR)
            break;
        if (k > 0)
            s += k, n -= k;
    }
}

// OSC 52。ssh 越しでも、手元の端末のクリップボードに入る（受け付けない端末もある）
void tty_copy(const char *s, size_t n)
{
    static const char digit[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    const unsigned char *p = (const unsigned char *)s;
    outs("\033]52;c;");
    for (size_t i = 0; i < n; i += 3) {
        unsigned v = p[i] << 16 | (i + 1 < n ? p[i + 1] << 8 : 0) | (i + 2 < n ? p[i + 2] : 0);
        char q[4] = {digit[v >> 18], digit[v >> 12 & 63], i + 1 < n ? digit[v >> 6 & 63] : '=', i + 2 < n ? digit[v & 63] : '='};
        out(q, 4);
    }
    outs("\033\\");
}

static void on_resize(int) { resized = 1; }

void tty_watch_size(void)
{
    sigset_t winch;
    sigemptyset(&winch);
    sigaddset(&winch, SIGWINCH);
    sigprocmask(SIG_BLOCK, &winch, nullptr);
    sigaction(SIGWINCH, &(struct sigaction){.sa_handler = on_resize}, nullptr);
}

void tty_size(int *cols, int *rows)
{
    struct winsize ws = {0};
    resized = 0;
    if (!ioctl(1, TIOCGWINSZ, &ws) && ws.ws_col && ws.ws_row)
        *cols = ws.ws_col, *rows = ws.ws_row;
}

int tty_key(int ms)
{
    unsigned char c;
    // SIGWINCH は、待っている間だけ受け取る（tty_watch_size で止めてある。描いている間に届いても、ここで気づく）
    sigset_t none;
    sigemptyset(&none);
    for (;;) {
        fd_set r;
        FD_ZERO(&r);
        FD_SET(key_fd, &r);
        int n = pselect(key_fd + 1, &r, nullptr, nullptr, ms < 0 ? nullptr : &(struct timespec){ms / 1000, ms % 1000 * 1000000L}, &none);
        if (resized)
            return KEY_RESIZED;
        if (n > 0)
            return read(key_fd, &c, 1) == 1 ? c : KEY_CLOSED;
        if (n == 0 || errno != EINTR)
            return KEY_NONE;
    }
}

bool tty_ready(void)
{
    fd_set r;
    FD_ZERO(&r);
    FD_SET(key_fd, &r);
    return select(key_fd + 1, &r, nullptr, nullptr, &(struct timeval){0}) > 0;
}
