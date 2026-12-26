// slimcc（ファイル単位のコンパイル）と slimld（リンク）のコマンド。シェルでは cc・ld の名前で使う
// （2026-11-07 までは slimcc・slimld）。アプリからは monocs_cc・monocs_ld。メッセージの名前は argv[0]
//
// Linux 上のクロスビルド（make kernel-slimcc）と同じ .o・kernel8.img を作る。
// コンパイルは cc/libslimcc.c の slimcc_compile_file、リンクは cc/ld.c の slimld_link。

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../libc/heap.h"
#include "../kernel/lock.h"
#include "../kernel/svc.h"
#include "cpu.h"
#include "cmd.h"
#include "ld.h"
#include "libslimcc.h"
#include "run.h"
#include "report.h"

#define MAX_ARGS 64

static const char *value(int argc, char **argv, int *i, const char *opt)
{
    const char *me = argv[0];
    // -I dir と -Idir の両方を受け付ける
    size_t n = strlen(opt);
    if (argv[*i][n])
        return argv[*i] + n;
    if (*i + 1 >= argc) {
        fprintf(stderr, "%s: %s needs an argument\n", me, opt);
        return nullptr;
    }
    return argv[++*i];
}

// -c のない cc（gcc と同じ）: .c をコンパイルして実行ファイルを作る（既定の名前は a.out）。
// -D・-U・-I・-std=・-l名前・-f… は run と同じに渡し、gcc でよく書く -O・-W・-g・-pipe などは読み捨てる
static int cc_executable(int argc, char **argv)
{
    // 入れ物は引数の数だけ取る（前は 64 個で、それより後のファイル・オプションを黙って捨てていた。2026-11-20）
    const char **files = malloc(sizeof *files * (size_t)argc), **flags = malloc(sizeof *flags * (size_t)(argc + 1));
    char **joined = calloc((size_t)argc, sizeof *joined);
    const char *out = "a.out";
    int nfiles = 0, nflags = 0, njoined = 0, r = 1;
    bool report = false;    // cc --report（os/slimcc/report.c）: 作らずに、使う OS の関数の一覧を出す
    if (!files || !flags || !joined) {
        fprintf(stderr, "%s: out of memory\n", argv[0]);
        goto done;
    }
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (!strcmp(a, "--report")) {
            report = true;
        } else if (!strcmp(a, "-o") && i + 1 < argc) {
            out = argv[++i];
        } else if ((!strcmp(a, "-I") || !strcmp(a, "-D") || !strcmp(a, "-U") || !strcmp(a, "-l")) && i + 1 < argc) {
            // -I DIR のように分けて書いたもの（run は -IDIR の形だけ読む）
            size_t n = strlen(a) + strlen(argv[i + 1]) + 1;
            char *j = malloc(n);
            if (!j) {
                fprintf(stderr, "%s: out of memory\n", argv[0]);
                goto done;
            }
            snprintf(j, n, "%s%s", a, argv[++i]);
            joined[njoined++] = j;
            flags[nflags++] = j;
        } else if (!strncmp(a, "-I", 2) || !strncmp(a, "-D", 2) || !strncmp(a, "-U", 2) || !strncmp(a, "-l", 2) ||
                   !strncmp(a, "-std=", 5) || !strncmp(a, "-f", 2)) {
            flags[nflags++] = a;
        } else if (a[0] == '-') {
            continue;   // -O2・-Wall・-g・-pipe・-L など
        } else {
            files[nfiles++] = a;
        }
    }
    flags[nflags] = nullptr;
    if (!nfiles) {
        fprintf(stderr, "%s: no input files\n", argv[0]);
        goto done;
    }
    if (report) {
        // 作るのと同じ道でコンパイルしてつなぎ（つなぐときに使う関数がわかる）、できた実行ファイルは捨てる
        static const char tmp[] = "/tmp/.cc-report";
        report_begin();
        r = slimcc_make_executable_files(files, nfiles, flags, tmp) ? 0 : 1;
        remove(tmp);
        if (r == 0)
            report_print(files, nfiles, flags);
        else
            report_print(files, 0, nullptr);    // 失敗したとき: 覚えたものを捨てるだけ（files は出さない）
        goto done;
    }
    r = slimcc_make_executable_files(files, nfiles, flags, out) ? 0 : 1;
done:
    for (int i = 0; i < njoined; i++)
        free(joined[i]);
    free(joined);
    free(flags);
    free(files);
    return r;
}

static int usage(const char *name)
{
    fprintf(stderr, "usage: %s [-c] [-o OUT.o] [-I DIR] [-D NAME[=VAL]] [-U NAME] [-isystem DIR] "
                    "[-nostdinc] [-ffunction-sections] [-fno-schedule-insns2] [-fno-unroll-loops] [-fno-tree-vectorize] [-fno-strict-aliasing] [-std=STD] FILE.c\n", name);
    return 1;
}

// 値だけの（引数のない）オプション。なければ false
static bool set_flag(SlimccOptions *opt, const char *a)
{
    if (!strcmp(a, "-nostdinc"))
        opt->nostdinc = true;
    else if (!strcmp(a, "-ffunction-sections"))
        opt->function_sections = true;
    else if (!strcmp(a, "-fno-schedule-insns2") || !strcmp(a, "-fschedule-insns2"))
        opt->no_schedule = a[2] == 'n';         // 命令の並べ替え（cc/sched_*.c。既定でする）
    else if (!strcmp(a, "-fno-unroll-loops") || !strcmp(a, "-funroll-loops"))
        opt->no_unroll = a[2] == 'n';           // ループの展開（cc/ir_*.c。既定でする）
    else if (!strcmp(a, "-fno-tree-vectorize") || !strcmp(a, "-ftree-vectorize"))
        opt->no_vectorize = a[2] == 'n';        // ループのベクトル化（cc/ir_vec.c。既定でする）
    else if (!strcmp(a, "-fno-strict-aliasing") || !strcmp(a, "-fstrict-aliasing"))
        opt->no_strict_aliasing = a[2] == 'n';  // 型による別名の判定（cc/ir_*.c。既定でする）
    else if (!strncmp(a, "-std=", 5))
        opt->std = a + 5;
    else
        return false;
    return true;
}

// FILE.c → FILE.o（ディレクトリはそのまま）。呼んだ側が free する
static char *object_name(const char *in)
{
    size_t n = strlen(in);
    const char *dot = strrchr(in, '.');
    if (dot && !strchr(dot, '/'))
        n = (size_t)(dot - in);
    char *out = malloc(n + 3);
    if (out) {
        memcpy(out, in, n);
        strcpy(out + n, ".o");
    }
    return out;
}

int slimcc_cmd(int argc, char **argv)
{
    bool compile_only = false;
    for (int i = 1; i < argc; i++)
        compile_only |= !strcmp(argv[i], "-c");
    if (!compile_only)
        return cc_executable(argc, argv);

    // 値を並べるオプション（終わりは NULL）
    struct { const char *name; const char *v[MAX_ARGS + 1]; int n; } lists[] = {
        {.name = "-I"}, {.name = "-D"}, {.name = "-U"}, {.name = "-isystem"},
    };
    SlimccOptions opt = {.include_paths = lists[0].v, .defines = lists[1].v, .undefines = lists[2].v,
                         .system_include_paths = lists[3].v};
    const char *out = nullptr, *in = nullptr;
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        int k = 0;
        while (k < 4 && strncmp(a, lists[k].name, strlen(lists[k].name)))
            k++;
        if (k < 4) {
            if (lists[k].n == MAX_ARGS || !(lists[k].v[lists[k].n++] = value(argc, argv, &i, lists[k].name)))
                return 1;
        } else if (!strcmp(a, "-c") || set_flag(&opt, a)) {
            continue;
        } else if (!strcmp(a, "-o")) {
            if (++i >= argc)
                return usage(argv[0]);
            out = argv[i];
        } else if (a[0] == '-') {
            fprintf(stderr, "%s: unknown option: %s\n", argv[0], a);
            return 1;
        } else if (in) {
            fprintf(stderr, "%s: only one input file is supported\n", argv[0]);
            return 1;
        } else {
            in = a;
        }
    }
    if (!in)
        return usage(argv[0]);
    char *made = out ? nullptr : object_name(in);
    if (!out && !made)
        return 1;
    int r = slimcc_compile_file(in, out ? out : made, &opt);
    slimcc_release();
    free(made);
    return r;
}

int slimld_cmd(int argc, char **argv)
{
    const char **inputs = calloc(argc + 1, sizeof(char *));
    if (!inputs)
        return 1;
    int n = 0;
    SlimldOptions opt = {};
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-o") && i + 1 < argc)
            opt.output = argv[++i];
        else if (!strcmp(argv[i], "-Map") && i + 1 < argc)
            opt.map = argv[++i];
        else if (!strcmp(argv[i], "-v"))
            opt.verbose = true;
        else if (argv[i][0] == '-') {
            fprintf(stderr, "%s: unknown option: %s\n", argv[0], argv[i]);
            free(inputs);
            return 1;
        } else
            inputs[n++] = argv[i];
    }
    if (!opt.output || !n) {
        fprintf(stderr, "usage: %s [-v] [-Map FILE] -o kernel8.img FILE.o... LIB.a...（Monocs のカーネルを作る）\n", argv[0]);
        free(inputs);
        return 1;
    }
    opt.inputs = inputs;
    int r = slimld_link(&opt);
    free(inputs);
    return r;
}

// 読んだヘッダーを覚えて、次の monocs_cc で使い回すか（monocs_cc_cache）。同じヘッダーを読むたくさんの .c を
// コンパイルするとき用で、その間にヘッダーが書き換わらないこと。切り替えるのはアプリの main から（コア 0）
static volatile bool cc_cache_on;
static int cc_cache_owner;      // 頼んだアプリ

void slimcc_app_cache(bool on)
{
    if (cpu_id() != 0 || on == cc_cache_on)
        return;
    cc_cache_owner = svc_owner();
    cc_cache_on = on;
    malloc_kernel_begin();
    slimcc_cache_files(on);
    malloc_kernel_end();
}

// アプリの終わり: 戻さずに終わった（止められた）とき、覚えを捨てる
void slimcc_app_cache_close_owner(int owner)
{
    if (cc_cache_on && cc_cache_owner == owner)
        slimcc_app_cache(false);
}

// アプリから呼ぶとき（monocs_cc・monocs_ld）。
//   - コンパイラは状態を次のコンパイルまで持つことがあるので、アプリの実行中でもカーネル用のヒープを使う
//     （os/libc/malloc.c）。
//   - 途中で止めると、コンパイラの状態が壊れて次のコンパイルがおかしくなる（セルフホストのビルドを Ctrl-C で
//     止めた後、次のビルドで例外になった）。止めてよいように後始末をそろえるのは確かめきれないので、
//     1 回のコンパイル・リンクの終わりまで中断（Ctrl-C、ほかのコアの仕事を止める知らせ）を後回しにする。
//     同期例外で止まったときは、深さは malloc_app_stop・lock_release_all（コア 0）、次の仕事の始め（コア 1〜3）で戻る
int slimcc_cmd_app(int argc, char **argv)
{
    abort_defer_begin();
    malloc_kernel_begin();
    // 覚えはコアごとに使い始める。コア 0 は slimcc_app_cache(false) かアプリの終わりまで使い続ける（それまで捨てない）
    bool share = cc_cache_on;
    if (share)
        slimcc_cache_files(true);
    int r = slimcc_cmd(argc, argv);
    if (share && cpu_id() != 0)
        slimcc_cache_files(false);
    malloc_kernel_end();
    abort_defer_end();
    return r;
}

int slimld_cmd_app(int argc, char **argv)
{
    abort_defer_begin();
    malloc_kernel_begin();
    int r = slimld_cmd(argc, argv);
    malloc_kernel_end();
    abort_defer_end();
    return r;
}
