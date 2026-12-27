// サービス: 裏で動き続けるプログラム（HTTP サーバーなど）。カーネルの外に置き、コア 3 で動かす
// （ユーザーと合意、2026-11-06。アプリ用のコアとサービス用のコアを分ける。非対称マルチプロセッシング）。
//
// サービスは C のファイルで、main の代わりに次を持つ（例: services/httpd.c）:
//   int  service_start(int argc, char **argv);  // 始めるとき 1 回（0 で成功）。なくてもよい
//   int  service_poll(void);                     // 繰り返し呼ぶ。待たずに戻り、仕事をしたら 0 以外を返す
//   void service_stop(void);                     // 止めるとき（なくてもよい）
// アプリと同じ OS API（ファイル、TCP、printf など）を使える。
//
// コア 3 は、サービスが 1 つでもある間はサービス用に取っておく（smp_reserve。アプリには 3 コアに見え、
// アプリが終わっても止めない）。コア 3 では、すべてのサービスの service_poll を順に呼び続ける（協調型）。
// どのサービスも仕事をしなかったら wfe で眠る（コア 0 の割り込みのたびに sev で起こす。os/board/rpi3/irq.c）。
// サービスが開いたファイルと TCP の接続は持ち主（svc_owner）を付け、アプリが終わっても閉じない。
// サービスの _Thread_local の変数（2026-12-18）: サービスはみなコア 3 の 1 本のスレッドで動くので、コア 3 の TLS の
// カーネルの分の後ろに、サービスごとに重ならない場所を取る（svc_tls_base。つなぐときに位置が決まる）。初期値は
// service_start の前に 1 回だけコア 3 で写す（apptls_fill）。サービスはスレッドを作れないので、写すのはここだけ
// サービスの関数（service_start・poll・stop）の中で例外が起きたとき、また SVC_LIMIT_SEC 秒たっても戻らない
// ときは、そのサービスだけを止める（2026-12-04。止まったサービスがコア 3 の ssh・HTTP・Wi-Fi の受信まで止め、
// Wi-Fi だけでつないでいると SD カードを直すしかなくなるため）。runner は関数を呼ぶ前に setjmp し（call_guarded）、
// 例外（smp_fault）や、コア 0 のタイマー（svc_tick）がメールボックスで知らせた時間切れ（smp_handle_irq）のとき、
// 例外から戻る先を svc_abort_return にして、runner のループに戻る。ロックを持っている間は後回し（時間切れは
// 次のタイマーで知らせ直す）。止めたサービスは、コア 0 が記録を書いてから片付ける（svc_check）。
// runner そのもの（Wi-Fi の受信など、カーネルの中）で例外が起きたら、コア 3 は待機に戻るので、すべての
// サービスを止めて後始末する（svc_check）。
// コア 3 の側（runner と見張り）は svc_run.c、ここはシェル（コア 0）の側（始める・止める・一覧・後始末）

#define _DEFAULT_SOURCE
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "svc_int.h"
#include "klog.h"
#include "smp.h"
#include "contap.h"
#include "ksym.h"
#include "tls.h"
#include "qpu.h"
#include "wifi.h"
#include "cpu.h"
#include "../libc/posix.h"
#include "../libc/pipe_os.h"
#include "../libc/epoll_os.h"
#include "../libc/socket_os.h"
#include "../fs/vfs.h"
#include "../net/tcp_api.h"
#include "../net/udp_api.h"
#include "../net/capture.h"
#include "../slimcc/run.h"

// 次に読み込むサービスの TLS の変数を置き始める位置（TP から）: 動いているサービスの TLS のいちばん後ろの、
// 64 バイト（memlink が許す境界の上限）にそろえた所。なければカーネルの TLS の後ろ（os/slimcc/run.c）
int64_t svc_tls_base(void)
{
    size_t end = tls_block_size();
    for (int i = 0; i < SVC_MAX; i++)
        if (svcs[i].used && svcs[i].has_tls && svcs[i].tls.off + svcs[i].tls.size > end)
            end = svcs[i].tls.off + svcs[i].tls.size;
    return (int64_t)((end + 63) & ~(size_t)63);
}

// 画面と記録（dmesg）の両方に 1 行
[[gnu::format(printf, 1, 2)]] static void say(const char *fmt, ...)
{
    char line[320];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    printf("%s\n", line);
    klog_printed("%s", line);
}

static void free_service(int i)
{
    vfs_close_owner(i + 1);
    socket_close_owner(i + 1);
    pipe_close_owner(i + 1);
    epoll_close_owner(i + 1);
    mman_close_owner(i + 1);
    qpu_close_owner(i + 1);
    tcp_api_close_owner(i + 1);
    udp_api_close_owner(i + 1);
    capture_close_owner(i + 1);
    if (svcs[i].img)
        slimcc_unload_program(svcs[i].img);
    if (svcs[i].argv) {
        for (int k = 0; k < svcs[i].argc; k++)
            free(svcs[i].argv[k]);
        free(svcs[i].argv);
    }
    memset(&svcs[i], 0, sizeof(svcs[i]));
}

// サービスのコアが止まっていたら後始末する。例外で止まっていたら true
static bool reap(void)
{
    if (!svc_runner_on || smp_busy(SVC_CORE))
        return false;
    bool ok = smp_wait(SVC_CORE);
    svc_runner_on = false;
    smp_reserve(SVC_CORE, false);
    if (ok)
        return false;
    say("svc: the service core stopped by an exception; all services are stopped");
    contap_close();     // telnet などがつないでいたコンソールの写しも閉じる
    for (int i = 0; i < SVC_MAX; i++)
        if (svcs[i].used)
            free_service(i);
    svc_cmd = CMD_NONE;
    return true;
}

// 止めたサービスの記録（dmesg）。番地はサービスの関数名か、カーネルの関数名に直す
static void report_failed(int i)
{
    char where[160] = "";
    uint64_t pc = svcs[i].failed_pc;
    size_t off = 0;
    const char *fn = svcs[i].img ? slimcc_symbol_at(svcs[i].img, (const void *)pc, &off) : nullptr;
    const char *file = nullptr;
    int line = 0;
    if (fn) {
        if (svcs[i].img && slimcc_line_at(svcs[i].img, (const void *)pc, &file, &line) && file)
            snprintf(where, sizeof(where), " at %s+0x%zx (%s:%d)", fn, off, file, line);
        else
            snprintf(where, sizeof(where), " at %s+0x%zx", fn, off);
    } else {
        uint64_t koff = 0;
        const char *why = nullptr;
        const char *kfn = ksym_load(&why) ? ksym_at_off(pc, &koff) : nullptr;
        if (kfn)
            snprintf(where, sizeof(where), " at %s+0x%llx [kernel]", kfn, (unsigned long long)koff);
        else
            snprintf(where, sizeof(where), " at 0x%llx", (unsigned long long)pc);
    }
    if (svcs[i].failed == SVC_STUCK)
        say("svc: %s did not return for %d seconds%s; stopped it", svcs[i].name, SVC_LIMIT_SEC, where);
    else
        say("svc: %s stopped by an exception%s", svcs[i].name, where);
}

void svc_check(void)
{
    for (int i = 0; i < SVC_MAX; i++)
        if (svcs[i].used && svcs[i].failed && !(svc_cmd != CMD_NONE && svc_cmd_idx == i)) {
            cpu_barrier();
            report_failed(i);
            free_service(i);
        }
    if (svc_runner_on && !smp_busy(SVC_CORE)) {
        wifi_set_offload(false);    // 例外で止まった: Wi-Fi の受信の仕事をコア 0 に戻す
        reap();
    }
}

static bool start_runner(void)
{
    if (svc_runner_on)
        return true;
    if (smp_cores() < SVC_CORE + 1 || smp_busy(SVC_CORE))
        return false;   // コア 3 がないか、アプリが使っている
    smp_reserve(SVC_CORE, true);
    svc_runner_on = true;
    if (!smp_run_reserved(SVC_CORE, svc_runner, nullptr)) {
        svc_runner_on = false;
        smp_reserve(SVC_CORE, false);
        return false;
    }
    return true;
}

// サービスのコアに頼み、終わるのを待つ。結果（失敗・例外なら -1）
static int post(int c, int i)
{
    svc_cmd_idx = i;
    svc_cmd_done = false;
    cpu_barrier();
    svc_cmd = c;
    cpu_wake_others();
    for (;;) {
        if (svc_cmd_done)
            return svc_cmd_result;
        if (!smp_busy(SVC_CORE)) {
            // runner が（サービスがなくなって）戻ったか、例外で止まった
            if (reap())
                return -1;
            if (!start_runner()) {
                svc_cmd = CMD_NONE;
                return -1;
            }
        }
    }
}

static const char *base_name(const char *path, char *buf, size_t size)
{
    const char *b = strrchr(path, '/');
    b = b ? b + 1 : path;
    snprintf(buf, size, "%s", b);
    char *dot = strrchr(buf, '.');
    if (dot && !strcmp(dot, ".c"))
        *dot = '\0';
    return buf;
}

static int find(const char *name)
{
    for (int i = 0; i < SVC_MAX; i++)
        if (svcs[i].used && !strcmp(svcs[i].name, name))
            return i;
    return -1;
}

// プログラムを読み込み、空いている枠に入れる（まだ動かさない）。枠の番号か、知らせを出して -1
static int load_service(const char *path, const char *name, int argc, char **argv)
{
    int i = 0;
    while (i < SVC_MAX && svcs[i].used)
        i++;
    if (i == SVC_MAX) {
        printf("svc: too many services\n");
        return -1;
    }
    Service *s = &svcs[i];
    s->img = slimcc_load_program(path, true);   // ソース（キャッシュあり）か実行ファイル
    if (!s->img) {
        klog_printed("svc: cannot load %s (compile error or no such file)", path);
        return -1;
    }
    s->used = true;
    snprintf(s->name, sizeof(s->name), "%s", name);
    snprintf(s->path, sizeof(s->path), "%s", path);
    s->start = (start_fn)slimcc_program_symbol(s->img, "service_start");
    s->poll = (poll_fn)slimcc_program_symbol(s->img, "service_poll");
    s->stop = (stop_fn)slimcc_program_symbol(s->img, "service_stop");
    if (!s->poll) {
        printf("svc: %s: service_poll() がありません\n", path);
        free_service(i);
        return -1;
    }
    AppTls tls;
    if (slimcc_image_tls(s->img, &tls.init, &tls.init_size, &tls.size, &tls.off)) {
        if ((int64_t)tls.off < svc_tls_base() || tls.off + tls.size > apptls_limit()) {
            printf("svc: %s: thread-local variables are too large (%zu bytes)\n", path, tls.size);
            free_service(i);
            return -1;
        }
        s->tls = tls;
        s->has_tls = true;
    }
    // 引数は、サービスが動いている間とっておく
    s->argv = calloc((size_t)argc + 1, sizeof(char *));
    for (int k = 0; s->argv && k < argc; k++) {
        s->argv[k] = strdup(argv[k]);
        if (!s->argv[k])
            break;
        s->argc++;
    }
    if (s->argc < argc || !s->argv) {
        printf("svc: %s: out of memory\n", path);
        free_service(i);
        return -1;
    }
    return i;
}

int svc_start(const char *path, int argc, char **argv)
{
    svc_check();
    char name[32];
    base_name(path, name, sizeof(name));
    if (find(name) >= 0) {
        printf("svc: %s is already running\n", name);
        return -1;
    }
    int i = load_service(path, name, argc, argv);
    if (i < 0)
        return -1;
    if (!start_runner()) {
        printf("svc: core %d is not available\n", SVC_CORE);
        free_service(i);
        return -1;
    }
    int r = post(CMD_START, i);
    if (r != 0) {
        if (svcs[i].used) {     // runner ごと例外で止まったときは、もう後始末してある
            if (svcs[i].failed)
                report_failed(i);
            else
                say("svc: %s: service_start failed (%d)", name, r);
            free_service(i);
        }
        svc_check();
        return -1;
    }
    klog_printf("svc: started %s", path);
    return 0;
}

int svc_stop(const char *name)
{
    svc_check();
    int i = find(name);
    if (i < 0) {
        printf("svc: %s is not running\n", name);
        return -1;
    }
    post(CMD_STOP, i);
    klog_printf("svc: stopped %s", name);
    if (svcs[i].used) {
        if (svcs[i].failed)
            report_failed(i);   // service_stop が戻らなかった・例外
        free_service(i);
    }
    // 最後のサービスなら、runner が戻ってコアが空くのを待つ
    for (int k = 0; k < 1000000 && svc_runner_on && smp_busy(SVC_CORE); k++)
        cpu_wake_others();
    svc_check();
    return 0;
}

// top（os/kernel/sysstat.c）: i 番目の枠のサービスの名前と、service_poll の中にいた時間。枠が空なら false
bool svc_stat(int i, char *name, size_t size, uint64_t *busy_ticks, uint64_t *polls, uint64_t *work_polls)
{
    if (i < 0 || i >= SVC_MAX || !svcs[i].used)
        return false;
    snprintf(name, size, "%s", svcs[i].name);
    *busy_ticks = svcs[i].busy_ticks;
    *polls = svcs[i].polls;
    *work_polls = svcs[i].work_polls;
    return true;
}

void svc_list(void)
{
    svc_check();
    int n = 0;
    for (int i = 0; i < SVC_MAX; i++)
        if (svcs[i].used) {
            uint64_t f = cpu_counter_hz();
            uint64_t us = svcs[i].max_ticks * 1000000 / f, out = svcs[i].max_out_ticks * 1000000 / f;
            printf("  %-12s %s%s (longest poll %llu.%03llu ms, %llu.%03llu ms outside kernel locks)\n", svcs[i].name,
                   svcs[i].path, svcs[i].active ? "" : " (stopped)", (unsigned long long)(us / 1000),
                   (unsigned long long)(us % 1000), (unsigned long long)(out / 1000), (unsigned long long)(out % 1000));
            n++;
        }
    if (!n)
        printf("  (no services)\n");
    printf("app cores: %d%s\n", smp_cores(), svc_runner_on ? " (core 3 runs the services)" : "");
}

void svc_autostart(void)
{
    FILE *f = fopen("/etc/services.txt", "r");
    if (!f)
        return;
    char line[256];
    while (fgets(line, sizeof(line), f)) {
        char *argv[16];
        int argc = 0;
        for (char *t = strtok(line, " \t\r\n"); t && argc < 15; t = strtok(nullptr, " \t\r\n"))
            argv[argc++] = t;
        if (argc == 0 || argv[0][0] == '#')
            continue;
        argv[argc] = nullptr;
        printf("svc: starting %s\n", argv[0]);
        svc_start(argv[0], argc, argv);
    }
    fclose(f);
}

bool svc_running(void)
{
    return svc_runner_on;
}

void svc_name_samples(void)
{
    for (int i = 0; i < SVC_MAX; i++)
        if (svcs[i].used && svcs[i].img)
            slimcc_name_samples(svcs[i].img, svcs[i].name);
}
