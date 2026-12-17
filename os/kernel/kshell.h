// カーネルのシェルの部分（os/kernel/kshell.c）: 起動の最後に /usr/bin/sh を動かし続ける、非常用のシェル、
// system()・popen、カーネルの中の 1 行の読み込み
#pragma once

[[noreturn]] void kshell_main(void);

// 1 行を読む（端末から直接。echo・Backspace・Ctrl-U）。文字数か、KSHELL_EOF（行頭の Ctrl-D）・KSHELL_CANCEL（Ctrl-C）
#define KSHELL_EOF      (-1)
#define KSHELL_CANCEL   (-2)
int kshell_read_line(const char *prompt, char *buf, int size);

// カーネルのコマンドか PATH のプログラムを、シェルなしで動かす（perf CMD）。終了の値
int kshell_run_argv(int argc, char **argv);

// POSIX の system()（OS の関数の表）。/usr/bin/sh -c で動かす
int shell_system(const char *cmd);
int shell_system_redirect(const char *cmd, const char *in_path, const char *out_path);  // popen 用
// シェルが最後に動かした行の終了の値（httpd の /.status）
int shell_last_status(void);
