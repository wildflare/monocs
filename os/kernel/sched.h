// コア 1〜3 の上で、アプリのスレッド（pthread）を交代で動かす（os/kernel/sched.c。2026-12-04）
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// 切り替えのときに残すもの（os/kernel/sched_switch.S と並びを合わせる）
struct sched_ctx {
    uint64_t x19_x30[12];   // x19〜x28、x29、x30
    uint64_t sp;
    uint64_t d8_d15[8];
    uint64_t fpcr;
    uint64_t tpidr_el0;     // TLS（スレッドごと）
    uint64_t tpidr_el1;     // スタックのあふれを調べる基準（vectors.S。スレッドごと）
};

typedef struct sched_thread {
    struct sched_ctx ctx;
    void (*fn)(void *);
    void *arg;
    struct sched_thread *next;  // 同じコアの輪
    int core;
    bool host;                  // コアのスタックで動く最初のスレッド（smp の仕事そのもの）
    bool host_done;             // host の関数が終わった（ほかのスレッドが終わるのを待っている）
    void *mem;                  // スタックと TLS（host は NULL）
} SchedThread;

// コア core（1〜3）に、最初のスレッドとして fn(arg) を始める（コアが空いていなければ false）。
// コアのスタックで動く（今までと同じく、1 本だけなら交代しない）
bool sched_start_host(int core, void (*fn)(void *), void *arg);
// スレッドを動かしているコア core に、もう 1 本足す（交代で動く）。stack はスタックの大きさ。
// コアが終わりかけなら false（呼んだ側は空いたコアを探し直す）
bool sched_add(int core, void (*fn)(void *), void *arg, size_t stack);
// コア core で動いているスレッドの数（0 = スレッドの仕事がない）
int sched_count(int core);
// このコアで今動いているスレッドの arg（コア 0・スレッドでなければ NULL）
void *sched_self(void);

// 待つところ（cpu_wait・pthread の待ち・sleep）: 同じコアにほかのスレッドがあれば交代して true（戻ったら条件を
// 見直す）。全員が待っているとき・ロックを持っているとき・1 本だけのときは false（呼んだ側がいつものように眠る）
bool sched_yield_wait(void);
// sched_yield: 同じコアにほかのスレッドがあれば交代する
void sched_yield_now(void);

// 交代させない区間（pthread の表のロックなど、短いスピンロックを持つ間）
void sched_nopreempt_begin(void);
void sched_nopreempt_end(void);

// smp.c から: コアのタイマー割り込み（時間で交代）・知らせ（スレッドが足された）
void sched_handle_irq(int core, bool timer, bool kick);
// smp.c から: 仕事を止めたとき（アプリの終わり・例外）。このコアのスレッドを捨て、コアのものに戻す
void sched_core_reset(int core);
// 使い終わったスタックを返す（ふつうの文脈で。pthread_create・pthread_join から）
void sched_reap(void);
// アプリの終わり（スタックはアプリのヒープと一緒に捨てられる）: 返すものの一覧を忘れる
void sched_forget(void);

void sched_switch(struct sched_ctx *from, const struct sched_ctx *to);    // sched_switch.S
