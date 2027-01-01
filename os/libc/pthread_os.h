// スレッド（os/libc/pthread.c）のカーネルの側
#pragma once
#include <stdatomic.h>
#include <stdint.h>

// main のスレッドの、アプリごとの状態（外側のアプリのものを控えて、終わったら戻す）
typedef struct {
    int policy, prio;       // pthread_setschedparam（覚えるだけ）
    void *cleanup;          // pthread_cleanup_push したもの
    int cancel_state, cancel_type;
    bool cancel_pending;
} PthreadApp;

// 取り消し（pthread_cancel）を受け付ける所。待つ関数が、始めと、眠りから覚めるたびに呼ぶ。頼まれていれば戻らない
// （pthread_exit(PTHREAD_CANCELED)）。OS のロックを持っている間は何もしない（外側の、ロックのない所で受け付ける）
extern atomic_bool pthr_cancel_used;    // だれかが pthread_cancel を呼んだ（ふだんは、これを見るだけ）
void pthr_cancel_act(void);
static inline void pthr_cancel_point(void)
{
    if (atomic_load_explicit(&pthr_cancel_used, memory_order_relaxed))
        pthr_cancel_act();
}
// PTHREAD_CANCEL_ASYNCHRONOUS: コア 1〜3 の割り込みの終わりに（os/kernel/smp.c）。戻る先 elr を変える
void pthr_cancel_irq(uint64_t *elr);

void pthread_app_begin(PthreadApp *outer);
// アプリ（入れ子の深さ level。app_depth）が終わった: そのアプリと中のアプリが作ったスレッドの記録・キーを消す
void pthread_app_end(const PthreadApp *outer, int level);
