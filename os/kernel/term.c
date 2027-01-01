// 端末の画面の大きさを、端末に問い合わせて知る
//
// USB シリアルや UART には、telnet の NAWS（RFC 1073）や ssh の window-change（RFC 4254）のように
// 画面の大きさを伝える仕組みがない。そこで Linux の resize コマンドと同じく、カーソルを右下の端に動かして
// 位置を問い合わせる（ECMA-48 / VT100 の CUP「ESC [ 行 ; 列 H」と DSR「ESC [ 6 n」。端末は
// CPR「ESC [ 行 ; 列 R」で答える）。カーソルの位置は DECSC・DECRC（ESC 7、ESC 8）で元に戻す。
// コンソールの出力は UART と USB の両方に出るので、両方の端末が答えることがある。最初の答えを使い、
// 少しの間は 2 つ目の答えも読み捨てる（シェルの入力に残らないように）。
// telnet でつながっているときは、telnet の NAWS（RFC 1073）で知らされた大きさを使う
// （サービス services/telnetd.c がコンソールの写し（os/kernel/contap.c）に知らせる）

#include <stdint.h>
#include "term.h"
#include "timer.h"
#include "uart.h"
#include "contap.h"
#include "rexec.h"
#include "svc.h"
#include "../libc/signal_os.h"

#define REPLY_TIMEOUT_US    300000  // 答えを待つ時間
#define EXTRA_WAIT_US       50000   // 2 つ目の答えを読み捨てる時間

static void put(const char *s)
{
    for (; *s; s++)
        uart_putc(*s);
}

// 答えを待つ間に届いた、答え以外の文字（キー入力）。終わったら受信バッファの先頭に戻す
static char kept[256];
static int nkept;

static void keep(const char *p, int n)
{
    for (int i = 0; i < n && nkept < (int)sizeof(kept); i++)
        kept[nkept++] = p[i];
}

// CPR を 1 つ読む（deadline まで）。読めたら true。答えでない文字は kept に残す
static bool read_cpr(uint64_t deadline, int *rows, int *cols)
{
    int state = 0, a = 0, b = 0;
    char seq[32];   // 答えかもしれない途中のバイト
    int nseq = 0;
    while (timer_now_us() < deadline) {
        if (!uart_has_input()) {
            uart_wait_input();
            continue;
        }
        char c = uart_getc();
        if (nseq < (int)sizeof(seq))
            seq[nseq++] = c;
        int next = -1;
        switch (state) {
        case 0: next = c == 0x1B ? 1 : -1; break;               // ESC
        case 1: next = c == '[' ? 2 : -1; a = b = 0; break;
        case 2:                                                  // 行
            if (c >= '0' && c <= '9') {
                a = a * 10 + (c - '0');
                next = 2;
            } else {
                next = c == ';' ? 3 : -1;
            }
            break;
        case 3:                                                  // 列
            if (c >= '0' && c <= '9') {
                b = b * 10 + (c - '0');
                next = 3;
            } else if (c == 'R' && a > 0 && b > 0) {
                *rows = a;
                *cols = b;
                return true;
            }
            break;
        }
        if (next < 0) {
            // 答えではなかった: ここまでのバイトはキー入力として残す（ESC なら、そこから読み直す）
            if (c == 0x1B && nseq > 1) {
                keep(seq, nseq - 1);
                seq[0] = c;
                nseq = 1;
                state = 1;
            } else {
                keep(seq, nseq);
                nseq = 0;
                state = 0;
            }
        } else {
            state = next;
        }
    }
    keep(seq, nseq);
    return false;
}

static int known_rows, known_cols;  // 最後にわかった大きさ（0 はまだ）
static bool no_answer;              // 最後に問い合わせたとき、答えがなかった（端末がつながっていない）

// ---- 大きさの変更に気づく（2027-01-01） ----
// USB シリアル・UART の端末は、窓の大きさを変えても知らせてこない。SIGWINCH を受ける（= 画面いっぱいに描く）アプリが
// 待っている間だけ、1 秒ごとに大きさを聞き（xterm の CSI 18 t。答えは CSI 8 ; 行 ; 桁 t。カーソルは動かない）、変わって
// いたら SIGWINCH を届ける。聞くのは、画面への出力が 0.1 秒止まっているときだけ（送っている途中の絵やエスケープの間に
// 割り込まない。描き続けるゲームなどでは聞かない）。3 回続けて答えがなければ、次に大きさがわかるまで聞かない
#define POLL_US         1000000
#define QUIET_US        100000
static uint64_t poll_at, quiet_since;
static uint32_t quiet_count;
static volatile int poll_missed;
static volatile uint64_t answered_at;   // 答えが届いた時刻（新しければ term_size はこれを使う）

// 聞く（答えは割り込みの中で term_size_answer に届く）
static void ask(uint64_t now)
{
    poll_at = now + POLL_US;
    poll_missed++;
    uart_expect_size(poll_at);
    put("\x1b[18t");
}

// 聞いて、答えを少しだけ待つ
static void ask_and_wait(void)
{
    uint64_t before = answered_at, now = timer_now_us();
    ask(now);
    while (answered_at == before && timer_now_us() - now < 100000)
        cpu_idle();
}

void term_poll(void)
{
    uint64_t now = timer_now_us();
    uint32_t count = contap_output_count();
    if (count != quiet_count) {
        quiet_count = count;
        quiet_since = now;
        return;
    }
    if (now < poll_at || now - quiet_since < QUIET_US || poll_missed >= 3 || !known_rows || no_answer)
        return;
    poll_at = now + POLL_US;
    if (contap_active() || rexec_running() || !contap_output_idle())
        return;
    ask(now);
    quiet_count = contap_output_count();
}

void term_size_answer(int rows, int cols)
{
    if (rows <= 0 || cols <= 0)
        return;
    poll_missed = 0;
    answered_at = timer_now_us();
    if (rows == known_rows && cols == known_cols)
        return;
    known_rows = rows;
    known_cols = cols;
    signal_post_winch();
}

int term_cols(void)
{
    int rows, cols;
    if (rexec_on_tty() && svc_owner() <= 0) {
        term_size(&rows, &cols);
        return cols;
    }
    if (contap_size(&rows, &cols))
        return cols;
    if (!known_cols) {
        term_size(&rows, &cols);
        known_cols = cols > 0 ? cols : 80;
    } else if (!no_answer && poll_missed < 3 && timer_now_us() >= poll_at) {
        ask_and_wait();     // 窓の大きさを変えているかもしれない
    }
    return known_cols;
}

bool term_size(int *rows, int *cols)
{
    // ssh -t の行: その ssh が知らせた大きさ（問い合わせない）
    if (rexec_on_tty() && svc_owner() <= 0) {
        *rows = 24;
        *cols = 80;
        return rexec_tty_size(rows, cols);
    }
    // telnet でつながっていれば、知らされた大きさ（NAWS。ウィンドウの大きさを変えるたびに届く）
    if (contap_size(rows, cols))
        return true;
    if (answered_at && timer_now_us() - answered_at < POLL_US / 2) {    // term_poll の答えが届いたばかり
        *rows = known_rows;
        *cols = known_cols;
        return true;
    }
    *rows = 24;
    *cols = 80;
    nkept = 0;
    put("\x1b" "7" "\x1b[999;999H" "\x1b[6n");
    bool ok = read_cpr(timer_now_us() + REPLY_TIMEOUT_US, rows, cols);
    if (ok) {
        int r, c;
        read_cpr(timer_now_us() + EXTRA_WAIT_US, &r, &c);
    }
    put("\x1b" "8");
    uart_rx_unread(kept, (size_t)nkept);    // 待つ間に届いたキーを、次に読まれるように戻す
    no_answer = !ok;
    if (ok) {
        known_rows = *rows;
        known_cols = *cols;
        poll_missed = 0;
    }
    return ok;
}
