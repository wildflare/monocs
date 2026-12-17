// カーネルのシェルの部分（2026-12-15。docs/simplify.md の 7）: シェルの言語は /usr/bin/sh（bin/sh）に出した。
// カーネルに残すのは、起動の最後の片付けと /usr/bin/sh を動かし続けること、/usr/bin/sh を読み込めないときの非常用の
// 小さなシェル、system()・popen（/usr/bin/sh -c）、カーネルの中の 1 行の読み込み（run -・(mdb)・非常用のシェル）
#define _DEFAULT_SOURCE
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "kshell.h"
#include "kcmd.h"
#include "app.h"
#include "clock.h"
#include "klog.h"
#include "klog_file.h"
#include "lock.h"
#include "cpu.h"
#include "smp.h"
#include "svc.h"
#include "version.h"
#include "uart.h"
#include "../libc/console.h"
#include "../libc/heap.h"
#include "../libc/termios_os.h"
#include "../slimcc/plan.h"
#include "../slimcc/run.h"
#include "../net/net.h"

#define SH_PATH "/usr/bin/sh"
#define LINE_MAX_LEN 1024

// ---- 1 行の読み込み（カーネルの中: run -・(mdb)・非常用のシェル）。行の編集は Backspace・Ctrl-U だけ ----
// 待ち方: ふつうは眠って待つだけ。非常用のシェルは、待つ間に ssh のコマンド・記録・サービスの見張りも進める
static void (*read_wait)(void) = uart_wait_input;

int kshell_read_line(const char *prompt, char *buf, int size)
{
    uart_puts(prompt);
    int n = 0;
    buf[0] = '\0';
    for (;;) {
        while (!uart_has_input())
            read_wait();
        unsigned char c = (unsigned char)uart_getc();
        if (c == '\r' || c == '\n') {
            uart_puts("\r\n");
            buf[n] = '\0';
            return n;
        }
        if (c == 0x03) {    // Ctrl-C
            uart_puts("^C\r\n");
            buf[0] = '\0';
            return KSHELL_CANCEL;
        }
        if (c == 0x04 && n == 0) {  // 行頭の Ctrl-D
            uart_puts("\r\n");
            return KSHELL_EOF;
        }
        if (c == 0x7F || c == 0x08) {
            if (n > 0) {
                do
                    n--;
                while (n > 0 && ((unsigned char)buf[n] & 0xC0) == 0x80);   // UTF-8 の 1 文字
                uart_puts("\b \b");
            }
            continue;
        }
        if (c == 0x15) {    // Ctrl-U
            while (n > 0) {
                n--;
                if (((unsigned char)buf[n] & 0xC0) != 0x80)
                    uart_puts("\b \b");
            }
            continue;
        }
        if (c < 0x20 || n + 1 >= size)
            continue;
        buf[n++] = (char)c;
        uart_putc((char)c);
    }
}

// ---- カーネルのコマンドか PATH のプログラムを、シェルなしで動かす（perf CMD）----
int kshell_run_argv(int argc, char **argv)
{
    if (argc < 1)
        return 2;
    const KCmd *k = kcmd_find(argv[0]);
    if (k)
        return k->fn(argc, argv);
    char path[LINE_MAX_LEN];
    if (!kcmd_find_app(argv[0], path, sizeof path)) {
        fprintf(stderr, "%s: コマンドがありません\n", argv[0]);
        return 127;
    }
    int r = slimcc_run_source(path, nullptr, nullptr, argc, argv);
    return r < 0 ? 1 : r & 0xFF;
}

// ---- system()・popen（OS の関数の表の system。os/libc/posix.c の popen）----
// POSIX の system(): /usr/bin/sh -c CMD を入れ子で動かして、終わるまで待つ。戻り値は Linux と同じ形（終了の値 << 8。
// シェルがシグナルで終わったら、シグナルの番号。2026-12-18）。
// 終わったら、カレントディレクトリと環境変数は元に戻る（カーネルが子のアプリの終わりに戻す。Linux で、子のプロセスの
// cd・export が親に効かないのと同じ）。cmd が NULL なら 1（シェルがある）。コア 0 のアプリからだけ（ほかは -1・ENOSYS）。
// in_path・out_path（popen）: 標準入力・標準出力をそのファイルに向ける（行の中のリダイレクトのほうが勝つ）
int shell_system_redirect(const char *cmd, const char *in_path, const char *out_path)
{
    if (!cmd)
        return 1;
    if (cpu_id() != 0 || !app_is_running()) {
        errno = ENOSYS;
        return -1;
    }
    int status = 1, signaled = 0;
    fflush(stdout);
    if (console_redirect_push()) {
        bool ok = (!out_path || console_redirect_out(out_path, false)) && (!in_path || console_redirect_in(in_path));
        bool pushed = ok && (in_path || out_path) ? console_redirect_push() : ok;
        if (pushed) {
            char *argv[] = {"sh", "-c", (char *)cmd, nullptr};
            unsigned stopped = slimcc_interrupted_apps;
            status = kcmd_run_program(SH_PATH, 3, argv);
            if (status < 0)
                status = 127;
            // Linux と同じく、シェル自身がシグナルで終わった（kill -TERM $$、例外）なら、シグナルの形
            // （WIFSIGNALED・WTERMSIG）。Ctrl-C・Ctrl-\ で中のコマンドを止めたときも（dash はそのシグナルで終わる。
            // man system の例が WIFSIGNALED と SIGINT で止まるかを見る）
            else if (slimcc_last_signal)
                signaled = slimcc_last_signal;
            else if (slimcc_interrupted_apps != stopped && (status == 130 || status == 131))
                signaled = status - 128;
            fflush(stdout);
            if (in_path || out_path)
                console_redirect_pop();
        }
        console_redirect_pop();
    }
    return signaled ? signaled & 0x7F : (status & 0xFF) << 8;
}

int shell_system(const char *cmd)
{
    return shell_system_redirect(cmd, nullptr, nullptr);
}

int shell_last_status(void)
{
    return kcmd_shell_status();
}

// ---- 非常用の小さなシェル（/usr/bin/sh を読み込めないとき）----
// 1 行を空白で分け、カーネルのコマンドか、プログラムのパス（/usr/bin/cp など）を動かすだけ（引用符・変数・パイプ・
// リダイレクトはない）。recv・nos.py push で /usr/bin/sh を直してから exit で戻す
static void rescue_shell(void)
{
    printf("\n*** %s を動かせません。非常用のシェルです（カーネルのコマンドと、プログラムのパスだけ。"
           "help で一覧、exit で %s をもう一度試す）\n", SH_PATH, SH_PATH);
    char line[LINE_MAX_LEN];
    for (;;) {
        fflush(stdout);
        // プロンプトを出してから待つ（2026-12-17。前は待ってから出していて、キーを打つまで見えなかった）
        read_wait = kcmd_wait_input;
        int n = kshell_read_line("rescue> ", line, sizeof line);
        read_wait = uart_wait_input;
        if (n < 0)
            continue;
        char *argv[64];
        int argc = 0;
        for (char *p = strtok(line, " \t"); p && argc < 63; p = strtok(nullptr, " \t"))
            argv[argc++] = p;
        argv[argc] = nullptr;
        if (argc == 0)
            continue;
        if (!strcmp(argv[0], "exit"))
            return;
        if (!strcmp(argv[0], "help")) {
            for (int i = 0; i < kcmd_count; i++)
                if (kcmd_table[i].usage)
                    printf("  %s\n", kcmd_table[i].usage);
            printf("  PATH  (プログラムのパス。例: /usr/bin/ls.c /)\n  exit  (%s をもう一度試す)\n", SH_PATH);
            continue;
        }
        if (!strcmp(argv[0], "cd")) {
            if (chdir(argc > 1 ? argv[1] : "/") != 0)
                printf("cd: %s\n", strerror(errno));
            continue;
        }
        struct stat st;
        if (kcmd_find(argv[0]))
            kcmd_set_shell_status(kshell_run_argv(argc, argv));
        else if (stat(argv[0], &st) == 0)
            kcmd_set_shell_status(slimcc_run_source(argv[0], nullptr, nullptr, argc, argv) & 0xFF);
        else
            printf("%s: コマンドがありません（help で一覧）\n", argv[0]);
    }
}

// path の中身を消す（フォルダは中から。path そのものは残す）。起動のときの /tmp 用
static void clear_dir(const char *path, int depth)
{
    for (;;) {  // 読みながら消すと読み飛ばしうるので、名前を少しずつ集めてから消す（開き直して繰り返す）
        DIR *d = opendir(path);
        if (!d)
            return;
        char names[32][256];    // 入れ子で呼ぶので static にしない
        int n = 0;
        struct dirent *e;
        while (n < 32 && (e = readdir(d)))
            if (strcmp(e->d_name, ".") && strcmp(e->d_name, ".."))
                snprintf(names[n++], sizeof names[0], "%s", e->d_name);
        closedir(d);
        if (n == 0)
            return;
        int removed = 0;
        for (int i = 0; i < n; i++) {
            char p[512];
            snprintf(p, sizeof p, "%s/%s", path, names[i]);
            struct stat st;
            if (stat(p, &st) == 0 && S_ISDIR(st.st_mode)) {
                if (depth < 8)
                    clear_dir(p, depth + 1);
                removed += rmdir(p) == 0;
            } else {
                removed += remove(p) == 0;
            }
        }
        if (removed == 0)
            return;     // 消せないものしか残っていない（止まらないように）
    }
}

// /etc/os-release（2026-12-15。Linux と同じく、プログラム・スクリプトが OS と版を見分ける）。Monocs はカーネルと
// 付いてくるものが 1 つなので、カーネルの版から作り、起動のときに違っていれば書き直す（カーネルを入れ替えても合う）
static void write_os_release(void)
{
    // VERSION_ID は決まり（os-release(5)）で使える文字が 0-9a-z._- だけなので、リリースの日付の部分（"+" の前）
    int idlen = (int)strcspn(monocs_version, "+");
    char want[512];
    int n = snprintf(want, sizeof want,
                     "NAME=\"Monocs\"\n"
                     "ID=monocs\n"
                     "VERSION=\"%s\"\n"
                     "VERSION_ID=\"%.*s\"\n"
                     "PRETTY_NAME=\"Monocs %s\"\n"
                     "HOME_URL=\"https://github.com/wildflare/monocs\"\n",
                     monocs_version, idlen, monocs_version, monocs_version);
    char have[512];
    size_t got = 0;
    FILE *f = fopen("/etc/os-release", "r");
    if (f) {
        got = fread(have, 1, sizeof have, f);
        fclose(f);
        if (got == (size_t)n && memcmp(have, want, got) == 0)
            return;
    }
    mkdir("/etc", 0755);
    f = fopen("/etc/os-release", "w");
    if (f) {
        fwrite(want, 1, (size_t)n, f);
        fclose(f);
    }
}

// ---- 起動の最後（前のカーネルの中のシェルの shell_main の始め）と、/usr/bin/sh を動かし続ける ----
[[noreturn]] void kshell_main(void)
{
    clear_dir("/tmp", 0);  // 起動のたびに /tmp を空にする（Linux の tmpfs と同じく、前の起動の一時ファイルを残さない）
    mkdir("/tmp", 0777);   // /tmp はいつもある（パイプの一時ファイル、mkstemp("/tmp/…") など）
    mkdir("/root", 0755);  // ホーム（HOME=/root。.profile・.shell_history・.ssh など）
    write_os_release();
    slimcc_plan_hook = kcmd_plan_refresh;   // Makefile のフォルダを動かす前に .monocs-plan を確かめる（os/kernel/kcmd.c）

    // /etc/services.txt に書いたサービスを始める（os/kernel/svc.c）
    clock_restore();    // 前に覚えた時刻（/etc/fake-hwclock.data）から始める（os/kernel/clock.c）
    net_mdns_start();   // 機械の名前（/etc/hostname）と NAME.local（os/net/net.c）
    svc_autostart();

    // SD カードに /autorun.c があれば、起動時にコンパイルして動かす（実機の確かめ用のイメージ。tools/mkimg.sh）
    struct stat ast;
    if (stat("/autorun.c", &ast) == 0) {
        printf("running /autorun.c\n");
        char *args[] = { "/autorun.c", nullptr };
        slimcc_run_source("/autorun.c", nullptr, nullptr, 1, args);
    }

    printf("\nMonocs %s shell. \"help\" でコマンドの一覧を表示します\n", monocs_version);
    klog_boot_done();   // ここまでの表示（起動の様子）は dmesg に残る。この先は、できごとだけを記録する
    klog_file_boot();   // SD カードの /var/log/dmesg にも残す（前の起動のものは dmesg.1。os/kernel/klog_file.c）
    for (;;) {
        // ログインのシェル（argv[0] が - で始まる: /root/.profile を読む）。シェルとして動かす（os/kernel/app.c）
        char *argv[] = {"-sh", nullptr};
        slimcc_run_as_shell_next();
        int r = slimcc_run_source(SH_PATH, nullptr, nullptr, 1, argv);
        if (r < 0) {
            rescue_shell();
            continue;
        }
        printf("\n%s が終わりました（終了の値 %d）。もう一度動かします\n", SH_PATH, r);
    }
}
