// カーネルのコマンド（2026-12-15 に bin/sh/sh.c から分けた。docs/simplify.md の 7）。シェルの言語（字句・構文・
// 展開・リダイレクト）とは分けて持ち、シェルは名前で呼ぶ（kcmd_find）。中身は前と同じ
// カーネルは -std=c23（ISO）でビルドするので、POSIX の宣言（strdup、strcasecmp など）を見えるようにする

#define _DEFAULT_SOURCE
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include "kshell.h"
#include "board.h"
#include "../slimcc/cmd.h"
#include "../slimcc/cache.h"
#include "wifi_cmd.h"
#include "../net/wbtrace.h"
#include "kcmd.h"
#include "kcmd_int.h"

#define SOURCE_MAX      (256 * 1024)
#define READ_EOF        KSHELL_EOF          // 行頭で Ctrl-D
#define READ_CANCEL     KSHELL_CANCEL       // Ctrl-C
// エラーは stderr へ（リダイレクトしても画面に出る。GNU と同じ）
void kcmd_report_errno(const char *what)
{
    fprintf(stderr, "%s: %s\n", what, strerror(errno));
}

// "." だけの行か Ctrl-D までを読み、malloc した文字列で返す
char *kcmd_read_text(void)
{
    char *text = malloc(SOURCE_MAX);
    if (!text) {
        printf("out of memory\n");
        return nullptr;
    }
    size_t len = 0;
    char line[LINE_MAX_LEN];
    printf("(\".\" だけの行か Ctrl-D で終わり、Ctrl-C で取り消し)\n");
    for (;;) {
        int n = kshell_read_line("> ", line, sizeof(line));
        if (n == READ_CANCEL) {
            free(text);
            return nullptr;
        }
        if (n == READ_EOF || strcmp(line, ".") == 0)
            break;
        if (len + n + 2 > SOURCE_MAX) {
            printf("too long\n");
            break;
        }
        memcpy(text + len, line, n);
        len += n;
        text[len++] = '\n';
    }
    text[len] = '\0';
    return text;
}

// perf（os/arch/aarch64/perf.c）
int cmd_perf(int argc, char **argv);
const char *const kcmd_groups[H_GROUPS] = {
    [H_PROG]  = "プログラムを動かす・作る",
    [H_FILE]  = "ファイルとフォルダ",
    [H_SHELL] = "シェル",
    [H_SYS]   = "機械の様子と設定",
    [H_DEV]   = "開発・試験用",
};

const KCmd kcmd_table[] = {
    { "run",      cmd_run,      H_PROG, "run FILE[.c]|DIR|- [ARGS]", "その場でコンパイルして動かす",
      "ファイルは作らない（2 回目からはキャッシュ）。.c は省ける。-std= -D -I -lNAME も使える。- はキーボードから打ち込んだもの" },
    { "cc",       slimcc_cmd,   H_PROG, "cc [-o PROG] FILE.c...", "実行ファイルを作る",
      "-c なら .o。-I -D -std= -lNAME。--report: 作らずに、使う OS の機能の一覧を出す" },
    { "svc",      cmd_svc,      H_PROG, "svc [list|start FILE|DIR [ARGS]|stop NAME]", "サービス（コア 3 で裏で動く）",
      "起動のときに始めるものは /etc/services.txt に書く" },
    { "cache",    cmd_cache,    H_PROG, "cache [clear [NAME|PATH]...]", "コンパイルのキャッシュの量・消す",
      "置き場所は /var/cache/slimcc。clear NAME・PATH ならそのプログラムの分だけ消す" },
    { "ld",       slimld_cmd,   H_PROG, "ld -o kernel8.img FILE.o... LIB.a...", "リンカ（カーネルを作る専用）", nullptr },

    { "sync",     cmd_sync,     H_FILE, "sync", "SD カードへの書き込みをすぐ済ませる",
      "ふだんは最初の書き込みから 1 秒以内にまとめて書く" },

    { "mem",      cmd_mem,      H_SYS, "mem [-r]", "メモリとファイルのキャッシュの使用量",
      "いちばん多かったときの量も出す。-r でそれを今の量に戻す" },
    { "clock",    board_cmd_clock,    H_SYS, "clock", "CPU のクロック・電圧・温度", nullptr },
    { "usb",      cmd_usb,      H_SYS, "usb", "USB のシリアルとネットワークの状態", nullptr },
    { "wifi",     cmd_wifi,     H_SYS, "wifi [start|scan|connect|disconnect|status]", "内蔵 Wi-Fi",
      "connect は /etc/wpa_supplicant.conf か SSID PASS。ほかに pm・perf・events など" },
    { "date",     cmd_date,     H_SYS, "date [-s @秒] [-z +0900] [+書式]", "日時（-s で決める）", nullptr },
    { "uptime",   cmd_uptime,   H_SYS, "uptime", "起動からの時間", nullptr },
    { "dmesg",    cmd_dmesg,    H_SYS, "dmesg [-c|-C]", "カーネルの記録",
      "起動の表示・例外・Wi-Fi・USB・サービスのできごと。-c は出して消す、-C は消すだけ" },
    { "perf",     cmd_perf,     H_SYS, "perf [-e EV,...] [-c] CMD...", "性能カウンタで数える",
      "キャッシュのミスなど。-l で数えられるものの一覧。perf record CMD でどの関数か、perf wait CMD でどこで待ったか" },
    { "watchdog", cmd_watchdog, H_SYS, "watchdog [on|off|status]", "固まったら再起動する", "off で止まったままにする" },
    { "wbtrace",  cmd_wbtrace,  H_SYS, "wbtrace [HOST PORT [FULL_BELOW] | off]", "SD カードへの書き出しを UDP で送る",
      "電源断の調べ用（tools/test/power/）" },
    { "reboot",   cmd_reboot,   H_SYS, "reboot [tryboot]", "再起動する", "tryboot: 次の 1 回だけ tryboot.txt で起動する" },
    { "poweroff", cmd_poweroff, H_SYS, "poweroff", "書き出して止まる（halt も同じ）", "その後は電源を切ってよい" },
    { "halt",     cmd_poweroff, H_NONE, nullptr, nullptr, nullptr },
    { "recv",     cmd_recv,     H_DEV, "recv PATH SIZE CRC32 [BLOCK]", "ファイルを受け取る（nos.py が使う）", nullptr },
    { "tryboot",  cmd_tryboot,  H_DEV, "tryboot [status|confirm]", "試しの起動（nos.py kernel が使う）", nullptr },
};

const int kcmd_count = sizeof kcmd_table / sizeof kcmd_table[0];

const KCmd *kcmd_find(const char *name)
{
    for (int i = 0; i < kcmd_count; i++)
        if (!strcmp(name, kcmd_table[i].name))
            return &kcmd_table[i];
    return nullptr;
}

// ---- シェル（/usr/bin/sh）を支える関数（2026-12-15。OS の関数の表。os/api/include/monocs_shell.h）----

const KCmd *kcmd_list(int *count)
{
    *count = kcmd_count;
    return kcmd_table;
}

const char *kcmd_group(int group)
{
    return group > 0 && group < H_GROUPS ? kcmd_groups[group] : "";
}
