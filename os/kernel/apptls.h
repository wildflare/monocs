// アプリの TLS の変数（_Thread_local。2026-12-11。os/kernel/apptls.c）
#pragma once
#include <stddef.h>
#include <stdint.h>

// つないだアプリの TLS: TP + off から size バイト。初めの init_size バイトは init の写し、残りは 0
typedef struct {
    const void *init;
    size_t init_size, size, off;
} AppTls;

// 今のスレッド（コア・交代するスレッド）が動かしているアプリの TLS（なければ nullptr）
extern _Thread_local const AppTls *apptls_cur;

// 次につなぐアプリの TLS を置き始める位置（TP から。今のアプリの TLS の後ろ、なければカーネルの TLS の後ろ）
int64_t apptls_next_base(void);
// 1 つのスレッドの TLS に置ける終わり（コアの TLS の大きさ）
size_t apptls_limit(void);
// このスレッドで d のアプリを動かす（d の TLS を初期値にし、apptls_cur にする。nullptr なら外すだけ）
void apptls_enter(const AppTls *d);
// このスレッドの TLS に d の初期値を写す（apptls_cur は変えない。サービス: os/kernel/svc.c）
void apptls_fill(const AppTls *d);
// 交代するスレッド（os/kernel/sched.c）の TLS（tp から）に、d の TLS の初期値と apptls_cur を置く
void apptls_setup_block(char *tp, const AppTls *d);
