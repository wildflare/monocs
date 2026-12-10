// コアごとの TLS（_Thread_local の変数）
#pragma once

// コア core の TLS を初期値で用意し、TPIDR_EL0 に設定する（各コアで、MMU を有効にした後に呼ぶ）
void tls_init(int core);
// スレッド（os/kernel/sched.c）の TLS: 大きさ（TCB を含む）と、mem（64 にそろえた）に初期値で作り、TP を返す
#include <stddef.h>
size_t tls_block_size(void);
// コアごとの TLS の領域の大きさ（1MB。アプリの TLS の上限。os/kernel/apptls.c）
size_t tls_area_size(void);
void *tls_init_block(void *mem, int core);
