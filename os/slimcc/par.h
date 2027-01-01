// 1 つのファイルを手分けしてコンパイルするためのコアの貸し借り（par.c。build.c の run_compile_many が使う）
#pragma once

#include <stdbool.h>

void par_reset(void);                   // コンパイルを分担する前に
void par_busy(int core, bool busy);     // core は自分のファイルをコンパイルしている（ほかのコアは、終わるまで手伝いを待つ）
// 自分のファイルは終わった: ほかのコアが終わるまで、頼まれたら手伝う
void par_help(void);
