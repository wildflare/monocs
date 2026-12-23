// slimcc（ファイル単位のコンパイル）と slimld（リンク）のコマンド。シェルと OS API から使う
#pragma once

// slimcc [-c] [-o OUT.o] [-I DIR]... [-D NAME[=VAL]]... [-std=STD] FILE.c|FILE.S|FILE.s
// 出力を省くと FILE.o。成功なら 0
int slimcc_cmd(int argc, char **argv);

// slimld [-v] [-Map FILE] -o kernel8.img FILE.o... LIB.a...
// Monocs のカーネル（os/board/rpi3/linker.ld と同じ配置）を作る。成功なら 0
int slimld_cmd(int argc, char **argv);
// アプリから（monocs_cc・monocs_ld）。カーネル用のヒープで動かす
int slimcc_cmd_app(int argc, char **argv);
int slimld_cmd_app(int argc, char **argv);
// monocs_cc_cache: 読んだヘッダーを monocs_cc の間で使い回す。close_owner はアプリの終わりに
void slimcc_app_cache(bool on);
void slimcc_app_cache_close_owner(int owner);

// monocs_cc_load（os/slimcc/ccload.c）: C のソースをコンパイルして、動いているプログラムの中に読み込む
void *slimcc_app_load(const char *path, const char *text, const char *const *flags);
void *slimcc_app_symbol(void *img, const char *name);
void slimcc_app_unload(void *img);
