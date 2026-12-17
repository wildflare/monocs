// カーネルのコマンド（2026-12-15。docs/simplify.md の 7）: 実機・カーネルに縛られたコマンド（run・cc・svc・cache・mem・
// clock・usb・wifi・date・uptime・dmesg・perf・watchdog・reboot・poweroff・recv・tryboot・sync など）。シェルの言語とは
// 分けて持ち、シェルは名前で呼ぶ（os/kernel/kcmd.c）
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "../api/include/monocs_shell.h"

// help の見出し（表の順に出す）
enum { H_NONE = MONOCS_KCMD_NONE, H_PROG, H_FILE, H_SHELL, H_SYS, H_DEV, H_GROUPS };

// usage は書き方、desc は一覧に出す短い説明、detail は help NAME で足す説明（なくてよい）。
// usage が nullptr のもの（halt など）は、同じ関数のほかの項目の説明を使う（help には出さない）
typedef MonocsKcmd KCmd;

extern const KCmd kcmd_table[];
extern const int kcmd_count;
extern const char *const kcmd_groups[H_GROUPS];

// 名前のコマンドの項目（なければ nullptr）
const KCmd *kcmd_find(const char *name);

// PATH のディレクトリを順に（区切りは :）。fn が true を返したら止めて true
bool kcmd_for_each_path(bool (*fn)(const char *dir, void *arg), void *arg);
// 名前のプログラムのパス（PATH の順に。/ を含む名前はその場所）。なければ false
bool kcmd_find_app(const char *name, char *path, size_t size);
// "." だけの行か Ctrl-D までを読み、malloc した文字列で返す（run -・write）
char *kcmd_read_text(void);

// ウォッチドッグで再起動する。sync なら、遅らせている SD カードへの書き込みを先に済ませる
// （sync でないのは、SD カードを直接書き換えた後。メモリ上の古い FAT などを書き戻さないように）
void system_reboot(bool sync);

// シェル（/usr/bin/sh）を支える関数（OS の関数の表。os/api/include/monocs_shell.h）
const KCmd *kcmd_list(int *count);
const char *kcmd_group(int group);
int kcmd_call(int argc, char **argv);
int kcmd_run_program(const char *path, int argc, char **argv);
void kcmd_wait_input(void);
int kcmd_timeout_push(double seconds, int sig, double kill_after);
void kcmd_set_shell_status(int status);
int kcmd_shell_status(void);
// ssh の exec の行を、シェル（/usr/bin/sh -c）で動かす（待つ間に。頼まれていなければ何もしない）
void kcmd_rexec_poll(void);
// .monocs-plan が古い・ないフォルダなら、/usr/bin/make --plan DIR で書き直す（os/slimcc/plan.c の slimcc_plan_hook）
void kcmd_plan_refresh(const char *path);
