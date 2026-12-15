// Linux 用のプロジェクトの Makefile から、Monocs でコンパイルするのに要るものを読む（/usr/bin/make。bin/make/makefile.c）
#pragma once
#include <stddef.h>

typedef struct {
    char **flags;       // コンパイラのオプション（-std= -D -U -I（絶対パス） -l名前（/lib にあるものだけ））
    int nflags;
    char **srcs;        // コンパイルする .c（絶対パス。Makefile の順）。わからなければ 0 個
    int nsrcs;
    char target[128];   // 既定のゴールからたどったプログラムの名前（fd、mi）。わからなければ ""
} MakeInfo;

// make の引数（目標 変数=値）を覚えるファイル（make が書いて、make_read が読む）
#define MAKE_ARGS_FILE ".monocs-make"
// 読んだ結果（プログラム・オプション・.c と、読んだもの）。カーネル（os/slimcc/plan.c）が読む
#define MAKE_PLAN_FILE ".monocs-plan"

// dir の Makefile（GNUmakefile、makefile、Makefile の順に探す）を読む。なければ false

bool make_read(const char *dir, MakeInfo *mi);
void make_free(MakeInfo *mi);

// 最後の make_read の結果と読んだものを dir/.monocs-plan に書く
bool make_write_plan(const char *dir, const MakeInfo *mi);
