// 待っていた時間を、待った場所ごとに集める（シェルの perf wait。waitprof.c）
#pragma once

#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>

enum { WAIT_SLEEP, WAIT_LOCK, WAIT_SD_READ, WAIT_SD_WRITE };

#define WAIT_APP_CALLS  4       // アプリの中の呼び出し元を何段まで覚えるか
#define WAIT_OS_CALLS   6       // OS の中（待った所に近いほうから）

typedef struct {
    int kind;                       // WAIT_*
    const void *what;               // WAIT_LOCK: どのロック
    uint64_t outer;                 // アプリが呼んだ OS の関数の中の番地（なければ 0）
    uint64_t app[WAIT_APP_CALLS];   // アプリの中の戻り先（近いほうから。0 はない）
    uint64_t os[WAIT_OS_CALLS];     // OS の中の戻り先（待った所に近いほうから。初めに見たもの）
    const char *app_names[WAIT_APP_CALLS];  // 「関数」か「関数 (ファイル:行)」。アプリの終わりに os/slimcc/faultprint.c が付ける
    uint64_t total, max;            // cpu_counter の数
    uint32_t count;                 // 待ちの数（続けて眠り直したものは 1 つ）
    uint32_t core0;                 // そのうちコア 0 のもの
    uint32_t by_tick;               // コア 0 のうち、10ms ごとのタイマーで目を覚まして終わったもの
} WaitSite;

extern atomic_bool waitprof_on;     // 集めている間だけ真

// t0〜t1（cpu_counter）の間、待っていた。集めていなければ、印を見るだけ
void waitprof_add(int kind, const void *what, uint64_t t0, uint64_t t1);
static inline void waitprof_note(int kind, const void *what, uint64_t t0, uint64_t t1)
{
    if (atomic_load_explicit(&waitprof_on, memory_order_relaxed))
        waitprof_add(kind, what, t0, t1);
}

// コア 0 の割り込み: 10ms のタイマーだけか、ほかの知らせ（USB・Wi-Fi・ほかのコア）もあるか
void waitprof_wake(bool tick_only);
static inline void waitprof_irq(bool tick_only)
{
    if (atomic_load_explicit(&waitprof_on, memory_order_relaxed))
        waitprof_wake(tick_only);
}

void waitprof_app_begin(void);      // アプリの実行の前後（os/slimcc/run.c。perf wait の、いちばん外側のアプリだけ）
void waitprof_app_end(void);
void waitprof_job(bool begin);      // コア 1〜3 の仕事の前後（os/kernel/smp.c）
WaitSite *waitprof_sites(int *n);   // 名前を付けるため。集めていなければ n は 0

int cmd_perf_wait(int argc, char **argv);
