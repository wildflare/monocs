// カーネルのコマンド: run・cache と、名前からアプリを探すところ（PATH）

#define _DEFAULT_SOURCE
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include "../slimcc/plan.h"
#include "../slimcc/run.h"
#include "../slimcc/cache.h"
#include "kcmd.h"
#include "kcmd_int.h"

// ウォッチドッグで再起動する（出典: Linux の drivers/watchdog/bcm2835_wdt.c の bcm2835_restart）
// reboot tryboot: 次の 1 回だけ、ファームウェアに config.txt の代わりに tryboot.txt を読ませる（Linux の reboot "0 tryboot"）
// run FILE.c|DIR|- [引数]: その場でコンパイルして動かす（ファイルは作らない。キャッシュで 2 回目から速い。2026-11-19 に戻した）
int cmd_run(int argc, char **argv)
{
    // -std=c17 などで規格を選ぶ（既定は gnu23）。-D・-U・-I・-l（/lib のライブラリ）も（ファイルの前に）
    const char *flags[argc + 1];    // 引数の数だけ（前は 31 個で、それより後のオプションをファイル名と取り違えた）
    int nflags = 0;
    bool watch = false;     // -w: ソースが書き換わるたびに動かし直す（2026-12-03）
    bool no_run = false;    // -n: コンパイルしてつなげるかを確かめ、キャッシュに入れるだけ（/usr/bin/make が使う。2026-12-15）
    while (argc >= 2 && (!strcmp(argv[1], "-w") || !strcmp(argv[1], "-n"))) {
        if (argv[1][1] == 'w')
            watch = true;
        else
            no_run = true;
        argc--;
        argv++;
    }
    while (argc >= 2 && argv[1][0] == '-' && argv[1][1] &&
           (strchr("sDUIl", argv[1][1]) || !strcmp(argv[1], "-fopenmp") || !strcmp(argv[1], "-g") ||
            !strcmp(argv[1], "-d") ||
            !strcmp(argv[1], "-fno-schedule-insns2") || !strcmp(argv[1], "-fschedule-insns2") ||
            !strcmp(argv[1], "-fno-tree-vectorize") || !strcmp(argv[1], "-ftree-vectorize") ||
            !strcmp(argv[1], "-fno-unroll-loops") || !strcmp(argv[1], "-funroll-loops") ||
            !strcmp(argv[1], "-fno-strict-aliasing") || !strcmp(argv[1], "-fstrict-aliasing"))) {
        flags[nflags++] = argv[1];
        argc--;
        argv++;
    }
    flags[nflags] = nullptr;
    if (argc < 2) {
        printf("usage: run [-w|-n] [-g] [-d] [-std=STD] [-DNAME[=VALUE]] [-UNAME] [-IDIR] [-lLIB] [-fopenmp] [-fno-schedule-insns2] [-fno-unroll-loops] [-fno-tree-vectorize] [-fno-strict-aliasing] FILE[.c]|DIR|- [ARGS...]\n");
        return 1;
    }
    if (watch && !strcmp(argv[1], "-")) {
        fprintf(stderr, "run: -w needs a file or a folder\n");
        return 2;
    }
    if (!strcmp(argv[1], "-")) {
        // run -: キーボードから打ち込んだ C をその場で実行する（2026-11-07 までのシェルの cc）
        char *src = kcmd_read_text();
        if (!src)
            return 1;
        int r = slimcc_run_source("-", src, flags, argc - 1, argv + 1);
        free(src);
        return r;
    }
    // run NAME: NAME（ファイル・フォルダ）がなく NAME.c があれば、それを（2026-11-19。名前で動かすときと同じ）
    struct stat st;
    char withc[LINE_MAX_LEN];
    if (stat(argv[1], &st) != 0) {
        snprintf(withc, sizeof withc, "%s.c", argv[1]);
        if (stat(withc, &st) == 0 && S_ISREG(st.st_mode))
            argv[1] = withc;
    }
    if (no_run) {
        if (nflags) {
            fprintf(stderr, "run: -n takes no compiler options (put them in the Makefile or compile_flags.txt)\n");
            return 2;
        }
        SlimccImage *img = slimcc_load_program(argv[1], false);
        if (!img)
            return 1;
        slimcc_free_image(img);
        return 0;
    }
    // プログラムには argv[1]（ファイル名）を argv[0] として渡す
    if (watch)
        return slimcc_run_watch(argv[1], flags, argc - 1, argv + 1);
    return slimcc_run_source(argv[1], nullptr, flags, argc - 1, argv + 1);
}

// コンパイルのキャッシュ（os/slimcc/cache.c）: 数・大きさ・使えた回数。clear で消す

// cache clear NAME|PATH: そのプログラムのキャッシュだけ消す（2026-11-21）。名前はシェルが動かすものと同じ探し方
// （PATH）、/ を含むか .c で終わるものはパス（ファイル・フォルダ）
static int cache_clear_one(const char *arg)
{
    char found[PATH_MAX], abs[PATH_MAX];
    struct stat st;
    size_t n = strlen(arg);
    bool as_path = strchr(arg, '/') || (n > 2 && !strcmp(arg + n - 2, ".c"));
    if (as_path && stat(arg, &st) == 0)
        snprintf(found, sizeof found, "%s", arg);
    else if (!kcmd_find_app(arg, found, sizeof found)) {
        fprintf(stderr, "cache: %s: not found\n", arg);
        return 1;
    }
    if (!realpath(found, abs) || stat(abs, &st) != 0) {
        fprintf(stderr, "cache: %s: not found\n", arg);
        return 1;
    }
    if (!S_ISDIR(st.st_mode) && slimcc_is_executable(abs)) {
        fprintf(stderr, "cache: %s: an executable (made with cc -o; it has no compile cache)\n", abs);
        return 1;
    }
    int removed = cache_clear_program(abs, S_ISDIR(st.st_mode));
    printf("%s: removed %d cached file%s (%s)\n", arg, removed, removed == 1 ? "" : "s", abs);
    return 0;
}

int cmd_cache(int argc, char **argv)
{
    if (argc >= 2 && !strcmp(argv[1], "clear")) {
        if (argc == 2) {
            cache_clear();
            printf("compile cache cleared\n");
            return 0;
        }
        int r = 0;
        for (int i = 2; i < argc; i++)
            r |= cache_clear_one(argv[i]);
        return r;
    }
    if (argc != 1) {
        printf("usage: cache [clear [NAME|PATH]...]\n");
        return 1;
    }
    int files;
    uint64_t bytes, hits, misses;
    cache_usage(&files, &bytes);
    cache_stats(&hits, &misses);
    printf("compile cache: %d files, %llu KB (/var/cache/slimcc). since boot: %llu used, %llu compiled\n", files,
           (unsigned long long)(bytes / 1024), (unsigned long long)hits, (unsigned long long)misses);
    if (cache_skipped())
        printf("the SD card is nearly full (less than 4 MB free): some programs were not saved in the cache\n");
    return 0;
}

// ---- アプリ（PATH: 既定は /apps:/bin） ----
// 組み込みのコマンドにない名前は、環境変数 PATH のディレクトリから順に探して run する（Linux と同じ）:
//   名前 → ディレクトリ/名前（ディレクトリ。中の .c をすべて。compile_flags.txt も）か ディレクトリ/名前.c
// 既定の PATH は /apps:/bin（os/libc/syscalls.c）。/bin は Monocs に付いてくるアプリ（リポジトリの bin/）、
// /apps は自分で作ったアプリ（mi など）。/apps が先なので、同じ名前なら自分のものが使われる
// （Linux の /root/apps が /usr/bin より先なのと同じ。ユーザーと合意、2026-11-07）。
// 組み込みのコマンドがいちばん先（同じ名前のアプリは隠れる）。変えるには export PATH=...（/.profile に書けば残る）
// PATH のディレクトリを順に（区切りは :）。fn が true を返したら止めて true
static bool for_each_path(bool (*fn)(const char *dir, void *arg), void *arg)
{
    const char *path = getenv("PATH");
    if (!path)
        path = "/root/apps:/usr/bin";
    while (*path) {
        const char *end = strchr(path, ':');
        size_t n = end ? (size_t)(end - path) : strlen(path);
        char dir[LINE_MAX_LEN];
        if (n > 0 && n < sizeof(dir)) {
            memcpy(dir, path, n);
            dir[n] = '\0';
            if (fn(dir, arg))
                return true;
        }
        path += n + (end ? 1 : 0);
    }
    return false;
}

typedef struct {
    const char *name;
    char *path;
    size_t size;
} FindApp;

static bool find_in(const char *dir, void *arg)
{
    FindApp *f = arg;
    struct stat st;
    snprintf(f->path, f->size, "%s/%s", dir, f->name);
    if (stat(f->path, &st) == 0 && (S_ISDIR(st.st_mode) || (S_ISREG(st.st_mode) && slimcc_is_executable(f->path))))
        return true;    // アプリのフォルダか、実行ファイル（make が作ったもの）
    snprintf(f->path, f->size, "%s/%s.c", dir, f->name);
    return stat(f->path, &st) == 0 && S_ISREG(st.st_mode);
}

// 名前のアプリのパス（PATH の順に、ディレクトリ/名前 か ディレクトリ/名前.c）。なければ false
// / を含む名前（/apps/mi、./tool、sub/app）は PATH を探さず、その場所を動かす（Linux と同じ）: アプリのフォルダ、
// .c のファイル、名前に .c を足したファイル、Makefile のプログラムの順。最後のものは、Linux で make した後に
// ソースのフォルダの中のプログラムを動かす形（./mi、~/dev/tools/miniedit/mi）: そのフォルダの Makefile が
// 作るプログラムの名前なら、フォルダを動かす（.monocs-plan。os/slimcc/plan.c。名前が見つからないときだけ読む）
static bool find_path_app(const char *name, char *path, size_t size)
{
    struct stat st;
    if (stat(name, &st) == 0) {
        size_t n = strlen(name);
        if (!S_ISDIR(st.st_mode) && (n < 2 || strcmp(name + n - 2, ".c")) && !slimcc_is_executable(name))
            return false;   // C のソースでも実行ファイル（make が作ったもの）でもないファイル
        snprintf(path, size, "%s", name);
        return true;
    }
    // 親のフォルダの Makefile がこの名前のプログラムを作るなら、そのフォルダ（Linux で make した後の ./prog と同じ）。
    // 同じ名前の .c（Lua の lua.c）より先に見る（2026-11-16。前は ./lua で lua.c だけを動かしていた）
    const char *slash = strrchr(name, '/');
    char dir[LINE_MAX_LEN], prog[128];
    if (slash == name)
        snprintf(dir, sizeof dir, "/");
    else
        snprintf(dir, sizeof dir, "%.*s", (int)(slash - name), name);
    if (slash[1] && plan_program_name(dir, prog, sizeof prog) && !strcmp(prog, slash + 1)) {
        snprintf(path, size, "%s", dir);
        return true;
    }
    snprintf(path, size, "%s.c", name);
    return stat(path, &st) == 0 && !S_ISDIR(st.st_mode);
}

bool kcmd_find_app(const char *name, char *path, size_t size)
{
    if (!name[0])
        return false;
    if (strchr(name, '/'))
        return find_path_app(name, path, size);
    FindApp f = {name, path, size};
    return for_each_path(find_in, &f);
}
