// スレッド（os/libc/pthread.c）のカーネルの側
#pragma once

// main のスレッドの、アプリごとの状態（外側のアプリのものを控えて、終わったら戻す）
typedef struct {
    int policy, prio;       // pthread_setschedparam（覚えるだけ）
    void *cleanup;          // pthread_cleanup_push したもの
} PthreadApp;

void pthread_app_begin(PthreadApp *outer);
// アプリ（入れ子の深さ level。app_depth）が終わった: そのアプリと中のアプリが作ったスレッドの記録・キーを消す
void pthread_app_end(const PthreadApp *outer, int level);
