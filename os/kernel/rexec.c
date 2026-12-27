// サービスから頼まれたシェルの 1 行を動かす（ssh の exec: `ssh monocs 'ls /'`）。
// サービス（コア 3）が rexec_start で行を頼み、シェル（コア 0）がプロンプトで入力を待っている間に取り出して動かす
// （bin/sh/sh.c の shell_rexec_poll。行の編集の途中でも、画面は変えない）。行の標準出力・標準エラーは
// 出力の輪（64KB）に、標準入力は入力の輪（16KB）から（リダイレクトの仕組み。os/libc/console.c）。
// 輪はどちらも、書く側 1 つ・読む側 1 つ（出力: コア 0 のアプリ（ほかのコアの printf は console.c の out_lock で
// 1 つずつ）→ サービス、入力: サービス → コア 0）。
// 出力の輪がいっぱいなら、サービスが読むまで待つ。サービスが 10 秒読まなければ（相手が止まった・サービスが落ちた）、
// 捨てる。サービスがやめたら（rexec_release）、動いているものを Ctrl-C と同じく止め、出力を捨て、入力を終わりにする。

#include <stdatomic.h>
#include <stdint.h>
#include <string.h>
#include "rexec.h"
#include "board.h"
#include "cpu.h"
#include "lock.h"
#include "timer.h"
#include "uart.h"
#include "../libc/signal_os.h"

#define CMD_MAX     8192
#define OUT_SIZE    (64 * 1024)
#define IN_SIZE     (64 * 1024)
#define STALL_US    10000000

enum { IDLE, QUEUED, RUNNING, DONE };

static atomic_int state = IDLE;
static atomic_bool cancelled;
static atomic_int exit_status;
static char cmd_buf[CMD_MAX];
static uint8_t out_ring[OUT_SIZE], in_ring[IN_SIZE];
static atomic_uint out_head, out_tail, in_head, in_tail;
static atomic_uint in_flushed;          // 止めるキーで捨てた所（ここまでの入力は読まない。書く側だけが進める）
static atomic_bool in_eof;
static atomic_bool on_tty;              // 端末を付けて頼まれた（ssh -t）
static atomic_int tty_rows, tty_cols;   // その大きさ（0 は知らない）
static atomic_bool out_waiting;         // コア 0 が、輪が空くのを眠って待っている
static _Atomic uint64_t last_read_us;   // サービスが最後に出力を読んだ時刻

static int start(const char *cmd, bool tty, int rows, int cols)
{
    size_t n = strlen(cmd);
    if (n >= CMD_MAX)
        return -1;
    int expect = IDLE;
    // 先に IDLE から抜けてから中身を用意する（QUEUED にするのは用意の後）
    if (!atomic_compare_exchange_strong(&state, &expect, -1))
        return -1;
    memcpy(cmd_buf, cmd, n + 1);
    atomic_store(&out_head, 0);
    atomic_store(&out_tail, 0);
    atomic_store(&in_head, 0);
    atomic_store(&in_tail, 0);
    atomic_store(&in_flushed, 0);
    atomic_store(&on_tty, tty);
    atomic_store(&tty_rows, rows);
    atomic_store(&tty_cols, cols);
    atomic_store(&in_eof, false);
    atomic_store(&cancelled, false);
    atomic_store(&last_read_us, timer_now_us());
    atomic_store(&state, QUEUED);
    return 0;
}

int rexec_start(const char *cmd)
{
    return start(cmd, false, 0, 0);
}

int rexec_start_tty(const char *cmd, int rows, int cols)
{
    return start(cmd, true, rows, cols);
}

bool rexec_on_tty(void)
{
    return atomic_load(&on_tty) && atomic_load(&state) == RUNNING;
}

void rexec_set_size(int rows, int cols)
{
    int r = atomic_exchange(&tty_rows, rows), c = atomic_exchange(&tty_cols, cols);
    if ((r != rows || c != cols) && rexec_on_tty())
        signal_post_winch();
}

bool rexec_tty_size(int *rows, int *cols)
{
    int r = atomic_load(&tty_rows), c = atomic_load(&tty_cols);
    if (r <= 0 || c <= 0)
        return false;
    *rows = r;
    *cols = c;
    return true;
}

int rexec_read(void *buf, int n)
{
    atomic_store(&last_read_us, timer_now_us());
    unsigned t = atomic_load_explicit(&out_tail, memory_order_relaxed);
    unsigned h = atomic_load_explicit(&out_head, memory_order_acquire);
    int k = (int)(h - t), first = OUT_SIZE - (int)(t % OUT_SIZE);
    if (k > n)
        k = n;
    if (first > k)
        first = k;
    memcpy(buf, out_ring + t % OUT_SIZE, (size_t)first);
    memcpy((uint8_t *)buf + first, out_ring, (size_t)(k - first));
    atomic_store(&out_tail, t + (unsigned)k);
    if (h - t - (unsigned)k <= OUT_SIZE / 2 && atomic_exchange(&out_waiting, false))
        board_wake_core0();
    return k;
}

// 端末の入力: 止めるキー（Ctrl-C・Ctrl-\\）と Ctrl-S・Ctrl-Q は、コンソールと同じくここで効かせる。行が始まるまでは
// 受け取らない（コンソールで動いているほかのアプリに効かないように）
static int write_tty(const uint8_t *s, int n)
{
    int st = atomic_load(&state);
    if (st != RUNNING)
        return 0;
    unsigned h = atomic_load_explicit(&in_head, memory_order_relaxed);
    int k = 0;
    for (; k < n && h - atomic_load_explicit(&in_tail, memory_order_acquire) < IN_SIZE; k++) {
        int key = uart_control_key((char)s[k]);
        if (key == UART_KEY_STOPPED)
            atomic_store(&in_flushed, h);   // アプリに効いた: まだ読まれていない入力を捨てる
        if (key != UART_KEY_PLAIN)
            continue;
        in_ring[h++ % IN_SIZE] = s[k];
        atomic_store_explicit(&in_head, h, memory_order_release);
    }
    if (k)
        board_wake_core0();
    return k;
}

int rexec_write(const void *p, int n)
{
    if (atomic_load(&on_tty))
        return write_tty(p, n);
    unsigned h = atomic_load_explicit(&in_head, memory_order_relaxed);
    unsigned t = atomic_load_explicit(&in_tail, memory_order_acquire);
    unsigned k = IN_SIZE - (h - t);
    if (n <= 0 || !k)
        return 0;
    if (k > (unsigned)n)
        k = (unsigned)n;
    unsigned first = IN_SIZE - h % IN_SIZE < k ? IN_SIZE - h % IN_SIZE : k;
    memcpy(in_ring + h % IN_SIZE, p, first);
    memcpy(in_ring, (const uint8_t *)p + first, k - first);
    atomic_store_explicit(&in_head, h + k, memory_order_release);
    board_wake_core0();     // 待っているコア 0 を起こす（2026-12-27。前は 10ms ごとのタイマーまで気づかず、毎秒 1.7MB だった）
    return (int)k;
}

void rexec_write_eof(void)
{
    atomic_store(&in_eof, true);
    board_wake_core0();
}

int rexec_status(void)
{
    atomic_store(&last_read_us, timer_now_us());
    return atomic_load(&state) == DONE ? atomic_load(&exit_status) : -1;
}

void rexec_release(void)
{
    int s = atomic_load(&state);
    if (s == QUEUED) {
        int expect = QUEUED;
        if (atomic_compare_exchange_strong(&state, &expect, IDLE))
            return;
        s = atomic_load(&state);    // ちょうどシェルが取り出した
    }
    if (s == RUNNING) {
        atomic_store(&cancelled, true);
        atomic_store(&in_eof, true);
        uart_raise_interrupt();     // Ctrl-\ と同じ（アプリなら止める、組み込みのコマンドの繰り返しなら止める）
        return;                     // シェルが終わったら IDLE に戻す（rexec_done）
    }
    if (s == DONE)
        atomic_store(&state, IDLE);
}

bool rexec_queued(void)
{
    return atomic_load(&state) == QUEUED;
}

const char *rexec_take(void)
{
    int expect = QUEUED;
    if (!atomic_compare_exchange_strong(&state, &expect, RUNNING))
        return nullptr;
    return cmd_buf;
}

void rexec_done(int status)
{
    if (atomic_exchange(&on_tty, false))
        uart_output_resume();
    atomic_store(&exit_status, status & 0xFF);
    atomic_store(&state, atomic_load(&cancelled) ? IDLE : DONE);
}

bool rexec_running(void)
{
    return atomic_load(&state) == RUNNING;
}

// lock を持って輪に入れる。いっぱいなら、lock を外して空くのを待つ（待つ間にアプリが Ctrl-C・timeout で
// 止められても、lock を持ったまま残らない。2026-11-19）。読まれないまま STALL_US たったら捨てる
void rexec_write_locked(const char *s, size_t n, struct klock *lock)
{
    while (n > 0) {
        klock_acquire(lock);
        if (atomic_load(&cancelled)) {
            klock_release(lock);
            return;
        }
        unsigned h = atomic_load_explicit(&out_head, memory_order_relaxed);
        size_t k = OUT_SIZE - (h - atomic_load_explicit(&out_tail, memory_order_acquire)), first = OUT_SIZE - h % OUT_SIZE;
        if (k > n)
            k = n;
        if (first > k)
            first = k;
        if (k == 1) {           // printf など（1 文字ずつ来る）の近道
            out_ring[h % OUT_SIZE] = (uint8_t)*s;
        } else {
            memcpy(out_ring + h % OUT_SIZE, s, first);
            memcpy(out_ring, s + first, k - first);
        }
        atomic_store_explicit(&out_head, h + (unsigned)k, memory_order_release);
        klock_release(lock);
        s += k;
        n -= k;
        if (n == 0)
            return;
        cpu_wake_others();      // サービスのコアを起こす
        if (timer_now_us() - atomic_load(&last_read_us) > STALL_US)
            return;             // 読まれない: 捨てる
        if (cpu_id() != 0) {
            cpu_wait();         // スレッドからの出力
            continue;
        }
        // 半分空くまで眠る（rexec_read がコア 0 を起こす）。割り込みを止めて調べてから眠るので、間に来た合図も落とさない
        uint64_t f = cpu_irq_save();
        atomic_store(&out_waiting, true);
        if (atomic_load(&out_head) - atomic_load(&out_tail) > OUT_SIZE / 2)
            cpu_idle();
        cpu_irq_restore(f);
        atomic_store(&out_waiting, false);
        if (!cpu_irqs_off())
            signal_point();
    }
}

void rexec_drain(int ms)
{
    uint64_t end = timer_now_us() + (uint64_t)ms * 1000;
    while (atomic_load(&state) == RUNNING && atomic_load(&out_tail) != atomic_load(&out_head) && timer_now_us() < end)
        cpu_idle();
}

int rexec_read_in(void *buf, int n)
{
    unsigned t = atomic_load_explicit(&in_tail, memory_order_relaxed);
    unsigned h = atomic_load_explicit(&in_head, memory_order_acquire);
    unsigned k = h - t;
    if (n <= 0 || !k)
        return 0;
    if (k > (unsigned)n)
        k = (unsigned)n;
    unsigned first = IN_SIZE - t % IN_SIZE < k ? IN_SIZE - t % IN_SIZE : k;
    memcpy(buf, in_ring + t % IN_SIZE, first);
    memcpy((uint8_t *)buf + first, in_ring, k - first);
    atomic_store_explicit(&in_tail, t + k, memory_order_release);
    cpu_wake_others();      // 空きを待っているサービスのコアを起こす
    return (int)k;
}

// 次に読む位置（止めるキーで捨てた分は飛ばす）
static unsigned tty_tail(void)
{
    unsigned t = atomic_load_explicit(&in_tail, memory_order_relaxed), f = atomic_load(&in_flushed);
    return (int)(f - t) > 0 ? f : t;
}

bool rexec_has_input(void)
{
    return tty_tail() != atomic_load_explicit(&in_head, memory_order_acquire);
}

int rexec_try_getc(void)
{
    unsigned t = tty_tail();
    if (t == atomic_load_explicit(&in_head, memory_order_acquire))
        return -1;
    int c = in_ring[t % IN_SIZE];
    atomic_store_explicit(&in_tail, t + 1, memory_order_release);
    return c;
}

bool rexec_input_ready(void)
{
    return atomic_load_explicit(&in_tail, memory_order_relaxed) != atomic_load_explicit(&in_head, memory_order_acquire) ||
           atomic_load(&in_eof) || atomic_load(&cancelled);
}

int rexec_getc(void)
{
    for (;;) {
        unsigned t = atomic_load_explicit(&in_tail, memory_order_relaxed);
        if (t != atomic_load_explicit(&in_head, memory_order_acquire)) {
            int c = in_ring[t % IN_SIZE];
            atomic_store_explicit(&in_tail, t + 1, memory_order_release);
            return c;
        }
        if (atomic_load(&in_eof) || atomic_load(&cancelled))
            return -1;
        // 割り込みを止めて調べてから眠る（調べた後に届いた合図でも起きる）
        uint64_t f = cpu_irq_save();
        if (!rexec_input_ready())
            cpu_idle();
        cpu_irq_restore(f);
        if (!cpu_irqs_off())
            signal_point();
    }
}
