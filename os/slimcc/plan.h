// フォルダの .monocs-plan（/usr/bin/make が Makefile を読んで書く。bin/make）を読む（os/slimcc/plan.c）。
// 2026-12-15 に、Makefile の読み方（約 2,000 行）をカーネルから /usr/bin/make に出した（docs/simplify.md の A2）
#pragma once
#include <stddef.h>

typedef struct {
    char **flags;       // コンパイラのオプション（-std= -D -U -I（絶対パス） -l名前（/usr/lib にあるものだけ））
    int nflags;
    char **srcs;        // コンパイルする .c（絶対パス。Makefile の順）。わからなければ 0 個
    int nsrcs;
    char target[128];   // 既定のゴールからたどったプログラムの名前（fd、mi）。わからなければ ""
} MakeInfo;

#define MAKE_PLAN_FILE ".monocs-plan"

bool plan_has_makefile(const char *dir);   // dir に GNUmakefile・makefile・Makefile のどれかがあるか
bool plan_fresh(const char *dir);          // .monocs-plan があって、make が読んだものがどれも変わっていないか

// dir の .monocs-plan を読む。Makefile がなければ false。.monocs-plan がない・古いときは、標準エラーに知らせて、
// あるものを使う（ないなら mi は空。シェルからは slimcc_plan_hook が先に make --plan で書き直させる）
bool plan_read(const char *dir, MakeInfo *mi);
void plan_free(MakeInfo *mi);

// dir の Makefile が作るプログラムの名前（シェルが DIR/名前 を DIR のプログラムとして動かすため）
bool plan_program_name(const char *dir, char *name, size_t size);

// .monocs-plan が古ければ make --plan DIR で書き直させる（シェルが入れる。os/shell/shell.c）。
// run.c が、プログラムを読み込む前に呼ぶ
extern void (*slimcc_plan_hook)(const char *path);
