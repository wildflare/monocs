// slimcc-a64（libslimcc）で C のソースをメモリ上でコンパイルし、その場で実行する
#pragma once

// 実行ファイル path（make・cc -o が作ったもの）を読み込んで main を呼ぶ（2026-11-17 から、ソースは直接動かさない。
// Linux と同じ）。戻り値は main の戻り値（または exit の引数）。実行ファイルでなければ・失敗したら -1
int slimcc_run_program(const char *path, int argc, char **argv);
// run: ソース（.c・フォルダ）か src（path は表示の名前）をその場でコンパイルして動かす（ファイルは作らない。
// 2 回目からはコンパイルのキャッシュで速い）。flags は -std=・-D・-U・-I・-l・-f…。path が実行ファイルならそれを動かす
int slimcc_run_source(const char *path, const char *src, const char *const *flags, int argc, char **argv);
// 最後に終わったアプリを終わらせたシグナル（例外 SIGSEGV、Ctrl-C SIGINT、Ctrl-\ SIGQUIT、既定の動きで終わった
// シグナル。ふつうに終わったら 0）と、Ctrl-C・Ctrl-\ で止めたアプリの数（system() の WIFSIGNALED。os/kernel/kshell.c）
extern int slimcc_last_signal;
extern unsigned slimcc_interrupted_apps;
// 次に動かすプログラムをシェルとして扱う（/usr/bin/sh。os/kernel/app.c の app_call_shell_next。2026-12-15）
void slimcc_run_as_shell_next(void);

// プログラム（実行ファイルか、ソースの .c・フォルダ）を読み込んで、OS の関数とつなぐ（実行はしない。サービスの
// 読み込み、os/kernel/svc.c）。ソースはコンパイルする（キャッシュあり）。失敗したら NULL。解放は slimcc_free_image
typedef struct SlimccImage SlimccImage;
SlimccImage *slimcc_load_program(const char *path, bool service);  // service: サービス（TLS の変数を置かない）
// 実行ファイル（make・cc -o が作る。Linux と同じく ./prog で動かす）: path（.c かフォルダ）をコンパイルして out に書く
bool slimcc_make_executable(const char *path, const char *const *flags, const char *out);
// cc -o OUT FILE.c...: いくつかの .c をコンパイルして 1 つの実行ファイルにする（flags は run と同じ）
bool slimcc_make_executable_files(const char *const *files, int nfiles, const char *const *flags, const char *out);
// path が Monocs の実行ファイルか（先頭の印で見る。FAT には実行の許可の印がない）
bool slimcc_is_executable(const char *path);
void *slimcc_program_symbol(SlimccImage *img, const char *name);
void slimcc_unload_program(SlimccImage *img);
// run -w: ソース（FILE.c とそのフォルダのヘッダー、フォルダならその下のソース・Makefile など）が書き換わるたびに
// 動かし直す（動いていれば止めて）。Ctrl-C で終わる（2026-12-03）
int slimcc_run_watch(const char *path, const char *const *flags, int argc, char **argv);
// タイマー割り込みから: run -w のアプリを、書き換わったので止めるか
bool slimcc_watch_due(void);
