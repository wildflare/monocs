// キー。打ったキー（INKEY$・INPUT$）と、今押しているキー（KEY）
//
// ふつうの端末は、キーを放したことを送らない。Windows Terminal の win32-input-mode（ESC [ ? 9001 h。Microsoft の
// 「Improved keyboard handling in Conpty」。postty も同じ）では、押す・放すたびに ESC [ Vk ; Sc ; Uc ; Kd ; Cs ; Rc _ が
// 届く（Kd が 1 なら押した）。KEY を使ったときだけこれにし、ここでいつものキーの並びに直す。この間は Ctrl-C も
// シグナルにならないので、ここで見て止める。行の編集に渡す前と終わるときに、必ず元に戻す
#include "basic.h"
#include <ctype.h>
#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

bool have_term;
static struct termios cooked;
static bool raw_mode;

static void on_break(int sig) { (void)sig; break_flag = 1; }

void keys_init(void)
{
    have_term = tcgetattr(0, &cooked) == 0;
    struct sigaction sa = {.sa_handler = on_break};     // SA_RESTART なし: 待っている read が戻る
    sigaction(SIGINT, &sa, NULL);
}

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

// ---- 押しているキー ----

static bool reports;                        // 押す・放すが届く状態にしている
static enum { NOT_ASKED, SUPPORTED, UNSUPPORTED } support;
static bool down[256], hit[256];            // hit は、前に調べてから押された（すぐ放しても見逃さない）
static uint8_t inq[256];                    // 直したキー。読む人がいなければ、古いものから捨てる
static int nin;

static void type_byte(int c)
{
    if (nin == sizeof(inq))
        memmove(inq, inq + 1, --nin);
    inq[nin++] = c;
}

static int raw_byte(int ms)
{
    struct pollfd p = {.fd = 0, .events = POLLIN};
    unsigned char c;
    return poll(&p, 1, ms) > 0 && read(0, &c, 1) == 1 ? c : -1;
}

static void key_event(const int *v)         // Vk, Sc, Uc, Kd, Cs, Rc
{
    static int high;                        // 2 つに分かれて届く文字（絵文字など）の前半
    int vk = v[0] & 255, c = v[2];
    if (!v[3]) {
        down[vk] = false;
        return;
    }
    if (vk == 'C' && (v[4] & 0x0C) && !(v[4] & 0x03)) {     // Ctrl だけ（Alt なし）
        break_flag = 1;
        return;
    }
    if (vk)
        down[vk] = hit[vk] = true;
    static const char arrows[] = "DACB";    // Vk 37〜40 は 左・上・右・下
    for (int n = v[5] > 0 && v[5] < 100 ? v[5] : 1; n > 0; n--) {
        if (vk >= 37 && vk <= 40 && !c) {
            type_byte(0x1B), type_byte('['), type_byte(arrows[vk - 37]);
        } else if (c >= 0xD800 && c < 0xDC00) {
            high = c;
        } else if (c) {
            char s[4];
            int u = c >= 0xDC00 && c < 0xE000 ? 0x10000 + ((high & 0x3FF) << 10) + (c & 0x3FF) : c;
            for (int i = 0, len = utf8_encode(s, u); i < len; i++)
                type_byte((uint8_t)s[i]);
        }
    }
}

// 端末から 1 つ（キーの知らせか、ほかの並びか、1 バイト）読んで inq へ。ms の間に来なければ false
static bool take(int ms)
{
    int c = raw_byte(ms), v[6] = {[5] = 1}, n = 0, nb = 0;
    if (c < 0)
        return false;
    uint8_t seq[64] = {c};
    if (c == 0x1B && (seq[++nb] = c = raw_byte(50)) == '[' && nb++) {
        bool digit = false;
        while ((c = raw_byte(50)) >= 0 && nb < (int)sizeof(seq)) {
            seq[nb++] = c;
            if (isdigit(c)) {
                v[n] = digit ? v[n] * 10 + c - '0' : c - '0';
                v[n] &= 0x1FFFFF;
                digit = true;
            } else if (c == ';' && n < 5) {
                n++;
                digit = false;
            } else {
                break;
            }
        }
        if (c == '_') {
            key_event(v);
            return true;
        }
    } else {
        nb += c >= 0;
    }
    for (int i = 0; i < nb; i++)            // 端末の答え・貼り付けた文字など。そのまま
        type_byte(seq[i]);
    return true;
}

static void on_kill(int sig)                // timeout などで止められるとき。端末をそのままにしない
{
    write(1, "\033[?9001l", 9);
    tcsetattr(0, TCSANOW, &cooked);
    _exit(128 + sig);
}

static bool reports_on(void)
{
    if (reports || support == UNSUPPORTED || !have_term || !isatty(1))
        return reports;
    term_raw();
    reports = true;
    memset(down, 0, sizeof(down));
    memset(hit, 0, sizeof(hit));
    if (support == SUPPORTED) {
        fputs("\033[?9001h", stdout);
        fflush(stdout);
        return true;
    }
    // できるか（DECRQM）を聞く。答えない端末もあるので、どれも答える DA1 を続けて送って待つ
    char buf[128];
    bool ok = ask_term("\033[?9001h\033[?9001$p\033[c", 'c', buf, sizeof(buf)) && strstr(buf, "[?9001;1$y");
    support = ok ? SUPPORTED : UNSUPPORTED;
    if (!ok) {
        fputs("\033[?9001l", stdout);
        fflush(stdout);
        reports = false;
        return false;
    }
    struct sigaction sa = {.sa_handler = on_kill};
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGHUP, &sa, NULL);
    sigaction(SIGQUIT, &sa, NULL);
    return true;
}

static void reports_off(void)
{
    if (!reports)
        return;
    char buf[128];
    ask_term("\033[?9001l\033[c", 'c', buf, sizeof(buf));  // 途中まで届いている知らせを読み切ってから
    reports = false;
    nin = 0;
}

void keys_poll(void)                        // 計算し続けている間も、Ctrl-C を見る
{
    while (reports && take(0))
        ;
}

int key_down(int n)                         // KEY(n)。n は INKEY$ と同じ番号。0 なら、放したことがわかる端末か
{
    if (n < 0 || n > 255)
        err(E_ILLEGAL);
    if (!reports_on())
        return 0;
    show_flush(false);
    fflush(stdout);
    keys_poll();
    if (break_flag)
        longjmp(top_jmp, JMP_BREAK);
    static const uint8_t arrows[4] = {39, 37, 38, 40};      // 28 右、29 左、30 上、31 下
    int vk = n >= 28 && n <= 31 ? arrows[n - 28] : toupper(n);
    bool on = !n || down[vk] || hit[vk];
    hit[vk] = false;
    return on ? -1 : 0;
}

// ---- 待つ ----

double now_sec(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec / 1e9;
}

void wait_until(double t)                   // now_sec() が t になるまで。Ctrl-C で止まる
{
    double d;
    while (!break_flag && (d = t - now_sec()) > 0) {
        if (reports) {
            int ms = d < 1000 ? (int)(d * 1000) : 1000000;
            if (take(ms) || ms)
                continue;
        }
        struct timespec ts = {.tv_sec = (time_t)d, .tv_nsec = (long)((d - (time_t)d) * 1e9)};
        if (nanosleep(&ts, NULL) < 0 && errno != EINTR)
            break;
    }
    if (break_flag)
        longjmp(top_jmp, JMP_BREAK);
}

// ---- 打ったキー ----

void term_cooked(void)
{
    reports_off();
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
    if (reports) {
        double end = now_sec() + ms / 1000.0;
        while (!npushed && !nin && !break_flag && take(ms > 0 ? (int)((end - now_sec()) * 1000) : 0))
            ;
        return npushed || nin;
    }
    return npushed || poll(&p, 1, ms) > 0;
}

// 端末から 1 バイト。ms まで待つ（戻したキーは見ない）
int read_key(int ms)
{
    term_raw();
    fflush(stdout);
    if (!reports)
        return raw_byte(ms);
    while (!nin)
        if (!take(ms))
            return -1;
    int c = inq[0];
    memmove(inq, inq + 1, --nin);
    return c;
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
    if (reports) {
        while ((k = read_key(100)) < 0 && !break_flag)
            ;
        if (break_flag)
            longjmp(top_jmp, JMP_BREAK);
        return k == '\n' ? '\r' : k;
    }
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
