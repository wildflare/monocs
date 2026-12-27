// アプリとシェルの「端末」の相手を選ぶ（2026-12-25）。
// ふだんはコンソール（UART・USB・telnet・ssh のログイン。uart_*）。`ssh -t HOST コマンド`（端末を付けて動かす行）の間は、
// その ssh の入力・出力の輪（os/kernel/rexec.c）。前は -t でも「端末ではない」と答えていて、tcgetattr が失敗し、
// ncurses が 8 ビット目を捨てて読み（日本語が Ctrl-A などに化け、mi で本文が消えた）、画面の大きさも伝わらなかった。
// サービス（コア 3）はいつもコンソール。カーネルの中の表示（例外など）は uart_puts のままで、コンソールに出る

#include "ttydev.h"
#include "cpu.h"
#include "lock.h"
#include "rexec.h"
#include "svc.h"
#include "timer.h"
#include "uart.h"
#include "../libc/signal_os.h"

static struct klock out_lock = KLOCK_INIT;

static bool remote(void)
{
    return rexec_on_tty() && svc_owner() <= 0;
}

bool ttydev_has_input(void)
{
    return remote() ? rexec_has_input() : uart_has_input();
}

void ttydev_wait_input(void)
{
    if (!remote()) {
        uart_wait_input();
        return;
    }
    uint64_t f = cpu_irq_save();    // 調べた後に届いた割り込みでも起きるように（uart_wait_input と同じ）
    if (!rexec_has_input())
        cpu_idle();
    cpu_irq_restore(f);
    signal_point();
}

char ttydev_getc(void)
{
    if (!remote())
        return uart_getc();
    int c;
    while ((c = rexec_try_getc()) < 0)
        ttydev_wait_input();
    return (char)c;
}

void ttydev_write(const char *s, size_t n)
{
    if (remote())
        rexec_write_locked(s, n, &out_lock);
    else
        uart_write(s, n);
}
