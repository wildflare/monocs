// プログラムの機械語（実行できて書けない）と定数（書けない）、変数（前後が無効）を置くメモリ（execmem.c）。ほかの RAM は実行できない
#pragma once
#include <stdbool.h>
#include <stddef.h>

#define EXEC_KEEP (-1000000)    // exec_alloc の owner: 持ち主の終わりでは解放しない（呼んだ側が exec_free する）

enum exec_kind { EXEC_CODE, EXEC_CONST, EXEC_DATA };     // EXEC_DATA: 変数。読み書きできて、前後が無効

void *exec_alloc(size_t size, enum exec_kind kind, int owner);  // 4KB の境界。取れなければ NULL
void exec_write_begin(void);    // ここから exec_write_end まで、機械語・定数を書ける（重ねてよい）
void exec_write_end(void);
bool exec_free(void *p);        // ここで配ったものでなければ false
void exec_free_owner(int owner);            // 持ち主（svc_owner の番号）が解放せずに終わったものを解放する
// アプリが自分で作った機械語（mmap・mprotect の PROT_EXEC）: [p, p + size) を含む 2MB の区切りを、実行できるようにする
bool exec_mark(void *p, size_t size);
void exec_unmark(void);                     // アプリが付けたものを、すべて元に戻す（いちばん外側のアプリの終わり）
