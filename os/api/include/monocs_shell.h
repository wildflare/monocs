// シェル（/usr/bin/sh）のための関数（2026-12-15。docs/simplify.md の 7）。Monocs のカーネルとシェルをつなぐもので、
// 約束の外（ほかのハードウェアの Monocs で同じに動くことは約束しない。ふつうのプログラムは使わない）
#pragma once
#include <stdbool.h>

// カーネルのコマンド（run・cc・svc・cache・mem・clock・usb・wifi・date・uptime・dmesg・perf・watchdog・reboot・
// poweroff・recv・tryboot・sync など。os/kernel/kcmd.c）
enum { MONOCS_KCMD_NONE, MONOCS_KCMD_PROG, MONOCS_KCMD_FILE, MONOCS_KCMD_SHELL, MONOCS_KCMD_SYS, MONOCS_KCMD_DEV,
       MONOCS_KCMD_GROUPS };
typedef struct {
    const char *name;
    int (*fn)(int argc, char **argv);
    int group;                          // help の見出し（MONOCS_KCMD_*）
    const char *usage, *desc, *detail;  // 書き方・短い説明・詳しい説明（usage が NULL なら help に出さない）
} MonocsKcmd;
const MonocsKcmd *monocs_kcmd_list(int *count);
const char *monocs_kcmd_group(int group);   // 見出しの名前
// argv[0] の名前のカーネルのコマンドを動かし、終了の値を返す。そういう名前がなければ -1
int monocs_kcmd(int argc, char **argv);

// プログラム（ソース・フォルダ・実行ファイル）を動かし、終了の値を返す（Linux のシェルと同じ: 例外 139、Ctrl-C 130、
// timeout 124。動かせなかったら -1）。argv[0] は打った名前のまま渡す
int monocs_run(const char *path, int argc, char **argv);

// 端末から読めるまで待つ。待つ間に、ssh の exec の行を動かし、記録・時刻・SD カードの書き出し・サービスの見張りを進める
void monocs_shell_wait_input(void);
// アプリのないところで押された Ctrl-C・Ctrl-\ の数（シェルの while などを止める）
unsigned monocs_interrupt_count(void);

// timeout: 秒後に、この後に動かすプログラムへシグナル sig を届ける（kill_after 秒たっても動いていれば止める。0 = なし）。
// 番号（-1 = いっぱい）。pop は push の逆の順に。期限で止めたら true
int monocs_timeout_push(double seconds, int sig, double kill_after);
bool monocs_timeout_pop(int slot);

// フォルダの Makefile が作るプログラムの名前（.monocs-plan。古ければ make --plan で書き直してから）。なければ false
bool monocs_program_name(const char *dir, char *name, unsigned long size);
// 0〜2 の向け先を、fd の番号を使わずに控える・戻す（リダイレクトの段。dup で控えると、動かすプログラムの open の
// 番号がずれる）。hold した控えは、put で必ず 1 回戻す（向け先の中身を閉じずに持っている）
void monocs_fd_hold(short saved[3]);
void monocs_fd_put(const short saved[3]);
// path を開いて 0〜2 の fd に向ける（open・dup2・close と同じ。ただし番号を 1 つもふさがない）。fd か -1
int monocs_fd_open(int fd, const char *path, int flags);

void monocs_shell_set_status(int status);  // 最後に動かした行の終了の値（httpd の /.status。nos.py cmd）
bool monocs_console_logout(void);           // telnet・ssh の接続を閉じる（シリアルのコンソールなら false）
