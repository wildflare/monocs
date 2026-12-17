// run -d: アプリの中で止めて調べるデバッガー（os/slimcc/debug.c。2026-12-04）
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "libslimcc.h"

// run -g の変数の表の 1 項目（cc/codegen.c の emit_dbg_table）
typedef struct {
    const char *name;
    const char *type;   // 「表示用の名前|型の形」
    int64_t addr;       // 局所変数は x29 からの位置、大域変数は番地
    int32_t size, kind;
} DbgVar;
_Static_assert(sizeof(DbgVar) == 32, "DbgVar");

enum { DV_SIGNED = 1, DV_UNSIGNED, DV_BOOL, DV_FLOAT, DV_DOUBLE, DV_PTR, DV_CHARPTR, DV_CHARARRAY, DV_OTHER, DV_CHAR };

// 関数 fn（始まりの番地。0 なら大域変数の表の i 番目）の表。structs に構造体の表の文字列
const DbgVar *dbg_vars_of(SlimccImage *img, uint64_t fn, int *n, const char **structs);
const DbgVar *dbg_global_table(SlimccImage *img, int i, int *n, const char **structs);
bool dbg_vars_any(SlimccImage *img);

// デバッガーで動かす: 始める前に (mdb) でブレークポイントなどを受ける。false なら動かさない（quit）
bool debug_session_begin(SlimccImage *img, const char *path);
// アプリが終わった（app_call から戻った）。ブレークポイントを外し、終わり方を出す
void debug_session_end(int status, bool faulted);
