// 画面（ANSI の端末）・キー・GPIO
#include "basic.h"
#include <errno.h>
#include <locale.h>
#include <poll.h>
#include <signal.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>
#include <wchar.h>

#if __has_include(<monocs_shell.h>)
#include "../sh/lineedit.h"     // 中身は edit.c
#define HAVE_LINE_EDIT 1
#endif
#if __has_include(<monocs_gpio.h>)
#include <monocs_gpio.h>
#define HAVE_GPIO 1
#endif

static struct termios cooked;
static bool have_term, raw_mode;

static void on_break(int sig) { (void)sig; break_flag = 1; }

int text_width(const char *s, int len)
{
    int w = 0;
    for (int i = 0; i < len;) {
        unsigned char c = s[i];
        if (c < 0x80) {
            w += c >= ' ' && c != 0x7F;
            i++;
            continue;
        }
        int n, u = utf8_decode(s + i, &n), k = wcwidth(u);
        w += k > 0 ? k : 0;
        i += n;
    }
    return w;
}

void term_init(void)
{
    setlocale(LC_ALL, "");
    screen.f = stdout;
    have_term = tcgetattr(0, &cooked) == 0;
    struct sigaction sa = {.sa_handler = on_break};     // SA_RESTART なし: 待っている read が戻る
    sigaction(SIGINT, &sa, NULL);
}

// ---- キー ----

static void term_raw(void)          // 1 文字ずつ・打った文字を出さない。Ctrl-C は効く
{
    if (!have_term || raw_mode)
        return;
    struct termios t = cooked;
    t.c_lflag &= ~(ICANON | ECHO);
    t.c_cc[VMIN] = 1;
    t.c_cc[VTIME] = 0;
    tcsetattr(0, TCSANOW, &t);
    raw_mode = true;
}

void term_cooked(void)
{
    if (raw_mode)
        tcsetattr(0, TCSANOW, &cooked);
    raw_mode = false;
}

static uint8_t pushed[8192];        // 端末への問い合わせの間に打たれたキー（貼り付けたプログラムも入る）
static int npushed, first_pushed;

void unread_key(int c)
{
    if (npushed < (int)sizeof(pushed))
        pushed[npushed++] = c;
}

int pushed_key(void)
{
    int c = first_pushed < npushed ? pushed[first_pushed++] : -1;
    if (first_pushed == npushed)
        first_pushed = npushed = 0;
    return c;
}

static bool key_ready(int ms)
{
    struct pollfd p = {.fd = 0, .events = POLLIN};
    return npushed || poll(&p, 1, ms) > 0;
}

// 端末から 1 バイト。ms まで待つ（戻したキーは見ない）
int read_key(int ms)
{
    term_raw();
    fflush(stdout);
    struct pollfd p = {.fd = 0, .events = POLLIN};
    unsigned char c;
    return poll(&p, 1, ms) > 0 && read(0, &c, 1) == 1 ? c : -1;
}

int read_key_wait(void)
{
    int k = pushed_key();
    if (k >= 0)
        return k;
    term_raw();
    show_flush(true);
    fflush(stdout);
    if (!have_term)
        return getchar();
    unsigned char c;
    ssize_t n;
    while ((n = read(0, &c, 1)) < 0 && errno == EINTR && !break_flag)
        ;
    if (break_flag)
        longjmp(top_jmp, JMP_BREAK);
    return n == 1 ? (c == '\n' ? '\r' : c) : -1;
}

// 打ってあるキー。なければ ""。矢印は N88-BASIC と同じ番号（右 28、左 29、上 30、下 31）
Str *inkey(void)
{
    if (!have_term)
        return str_new("", 0);
    if (!raw_mode)
        term_raw();
    if (!key_ready(0)) {
        // 打つのを待って回るプログラムが CPU を使い切らないように、少しだけ眠る（1ms なので速さは変わらない）
        show_flush(false);
        fflush(stdout);
        nanosleep(&(struct timespec){.tv_nsec = 1000000}, NULL);
        return str_new("", 0);
    }
    char s[4] = {read_key_wait()};
    int n = 1;
    if (s[0] == 0x1B && key_ready(20)) {
        int c = read_key_wait();
        if (c == '[' || c == 'O') {
            c = read_key_wait();
            static const char arrows[] = {'A', 30, 'B', 31, 'C', 28, 'D', 29};
            for (int i = 0; i < 8; i += 2)
                if (c == arrows[i])
                    return str_new(&arrows[i + 1], 1);
            while (c >= '0' && c <= ';')            // F1 などの長い列は読み捨てる
                c = read_key_wait();
        }
        return str_new(s, 1);
    }
    for (int k = (unsigned char)s[0] >= 0xC0 ? utf8_len(s[0]) : 1; n < k; n++)
        s[n] = read_key_wait();
    return str_new(s, n);
}

int read_line(const char *prompt, char *buf, int size, const char *preset, bool history)
{
    show_flush(true);
    fflush(stdout);
    term_cooked();
    screen.col = 0;
#ifdef HAVE_LINE_EDIT
    if (have_term && isatty(1)) {
        line_edit_preset(preset);
        int n = line_edit(prompt, buf, size, NULL, history);
        if (n > 0 && history)
            line_edit_add_history(buf);
        break_flag = 0;
        if (n >= 0) {
            show_typed(prompt, strlen(prompt));
            show_typed(buf, n);
            show_typed("\n", 1);
        } else {
            show_unknown();
        }
        return n;
    }
#endif
    (void)history;
    (void)preset;
    if (have_term)
        fputs(prompt, stdout), fflush(stdout);
    if (!fgets(buf, size, stdin)) {
        bool stopped = break_flag;
        clearerr(stdin);
        break_flag = 0;
        return stopped ? -2 : -1;
    }
    int n = strcspn(buf, "\r\n");
    buf[n] = '\0';
    if (have_term) {
        show_typed(prompt, strlen(prompt));
        show_typed(buf, n);
        show_typed("\n", 1);
    }
    return n;
}

// ---- 画面 ----

static bool colored;

void stmt_cls(void)                 // 1（なし）文字、2 絵、3 両方
{
    int n = at_end() ? 1 : expr_range(1, 3);
    if (n >= 2)
        gfx_clear();
    if (n != 2) {
        fputs("\033[H\033[2J", stdout);
        show_clear_text();
        screen.col = 0;
    }
}

void stmt_locate(void)              // LOCATE 桁,行（どちらも 0 から）[,カーソルを出すか]
{
    int x = screen.col, y = -1;
    if (ip->op != ',')
        x = expr_range(0, 999);
    if (accept(',') && ip->op != ',')
        y = expr_range(0, 999);
    if (accept(','))
        fputs(expr_int() ? "\033[?25h" : "\033[?25l", stdout);
    if (y >= 0)
        printf("\033[%d;%dH", y + 1, x + 1);
    else
        printf("\033[%dG", x + 1);
    show_move(x, y);
    screen.col = x;
}

// COLOR 文字の色[,背景の色[,縁の色[,絵の色]]]。0 黒 1 青 2 赤 3 紫 4 緑 5 水色 6 黄 7 白
// COLOR=(番号,色) は、絵の番号の色を変える
void stmt_color(void)
{
    static const uint8_t ansi[8] = {0, 4, 1, 5, 2, 6, 3, 7};
    if (accept('=')) {
        expect('(');
        int n = expr_range(0, 7);
        expect(',');
        palette[n] = expr_range(0, 7);
        expect(')');
        show_dirty_all();
        return;
    }
    int v[4] = {-1, -1, -1, -1};
    for (int i = 0; i < 4 && !at_end(); i++) {
        if (ip->op != ',')
            v[i] = expr_range(0, 7);
        if (!accept(','))
            break;
    }
    if (v[0] >= 0)
        v[0] == 7 ? printf("\033[39m") : printf("\033[%dm", 90 + ansi[v[0]]);     // 7 は端末のふつうの色
    if (v[1] >= 0) {
        v[1] == 0 ? printf("\033[49m") : printf("\033[%dm", 40 + ansi[v[1]]);
        gfx_bg = v[1];
    }
    if (v[3] >= 0)
        gfx_fg = v[3];
    show_color(v[0], v[1]);
    colored = true;
}

void term_exit(void)
{
    fresh_line();
    show_flush(true);
    int y = show_end(), w, h;           // 絵の上にシェルのプロンプトを書かない。下に空きがなければ 1 行送る
    if (y >= 0) {
        show_window(&w, &h);
        printf("\033[%d;1H%s", y + 1, y >= h ? "\n" : "");
    }
    if (colored)
        fputs("\033[0m", stdout);
    fputs(have_term && isatty(1) ? "\033[?25h" : "", stdout);
    fflush(stdout);
    term_cooked();
}

void stmt_sleep(void)               // SLEEP 秒（小数も）
{
    double d = expr_num();
    if (!(d >= 0 && d < 1e9))
        err(E_ILLEGAL);
    show_flush(true);
    fflush(stdout);
    struct timespec ts = {.tv_sec = (time_t)d, .tv_nsec = (long)((d - (time_t)d) * 1e9)};
    while (nanosleep(&ts, &ts) < 0 && errno == EINTR && !break_flag)
        ;
    if (break_flag)
        longjmp(top_jmp, JMP_BREAK);
}

// ---- GPIO ----

#ifdef HAVE_GPIO
static gpio_line *pins[64];
static int pin_mode[64];

static gpio_line *pin_open(int pin, int mode)
{
    if (pin < 0 || pin >= 64)
        err(E_ILLEGAL);
    if (pin_mode[pin] != mode) {
        char name[16];
        if (pins[pin])
            gpio_close(pins[pin]);
        sprintf(name, "GPIO%d", pin);
        pins[pin] = gpio_open(name, mode);
        pin_mode[pin] = pins[pin] ? mode : 0;
        if (!pins[pin])
            err(E_ILLEGAL);
    }
    return pins[pin];
}

int gpio_value(int pin) { return gpio_get(pin_open(pin, GPIO_INPUT | GPIO_PULL_UP)); }
static void gpio_output(int pin, int v) { gpio_set(pin_open(pin, GPIO_OUTPUT), v); }
#else
int gpio_value(int pin) { (void)pin; err(E_ILLEGAL); }
static void gpio_output(int pin, int v) { (void)pin, (void)v; err(E_ILLEGAL); }
#endif

void stmt_gpio(void)                // GPIO ピン,値（出力）。読むのは関数の GPIO(ピン)（プルアップの入力）
{
    int pin = expr_int();
    expect(',');
    gpio_output(pin, expr_int() != 0);
}
