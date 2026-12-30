// sh: Monocs のシェル（2026-12-15 にカーネルの中から /usr/bin/sh に出した。docs/simplify.md の 7）。
// 言語（字句・構文の木・展開・if・for・関数・リダイレクト・パイプ）、行の編集（lineedit.c）、組み込みのコマンド。
// カーネルのコマンド（run・cc・svc・mem・reboot など）とプログラムの実行は、カーネルの関数で（monocs_shell.h）。
//   sh [-l]            対話（-l・argv[0] が - で始まるときは /root/.profile を先に。カーネルが起動の最後に動かす）
//   sh -c CMD [ARG...] 1 つの文を動かす（system()・popen・ssh の exec）
//   sh FILE [ARG...]   スクリプト
#define _DEFAULT_SOURCE
#include <dirent.h>
#include <fnmatch.h>
#include <signal.h>
#include <limits.h>
#include <fcntl.h>
#include <errno.h>
#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>
#include <time.h>
#include <poll.h>
#include <glob.h>
#include <locale.h>
#include <sys/ioctl.h>
#include <sys/resource.h>
#include <sys/utsname.h>
#include <termios.h>
#include <monocs_shell.h>
#include "lineedit.h"

static int run_command(int argc, char **argv);

#define LINE_MAX_LEN    1024
#define TEXT_MAX        8192    // 続きの行をつないだ文の長さ
#define SOURCE_MAX      (256 * 1024)

#define READ_EOF        LINE_EDIT_EOF       // 行頭で Ctrl-D
#define READ_CANCEL     LINE_EDIT_CANCEL    // Ctrl-C


// エラーは stderr へ（リダイレクトしても画面に出る。GNU と同じ）
static void report_errno(const char *what)
{
    fprintf(stderr, "%s: %s\n", what, strerror(errno));
}

typedef MonocsKcmd KCmd;
enum { H_NONE = MONOCS_KCMD_NONE, H_PROG, H_FILE, H_SHELL, H_SYS, H_DEV, H_GROUPS };

static uint64_t now_us(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000 + (uint64_t)ts.tv_nsec / 1000;
}

// 端末の桁数（パイプ・ファイルに向けていても端末の幅。help | less）
static int term_cols(void)
{
    struct winsize ws;
    for (int fd = 0; fd < 3; fd++)
        if (ioctl(fd, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 0)
            return ws.ws_col;
    return 80;
}

#define SOURCE_MAX      (256 * 1024)

// "." だけの行か Ctrl-D までを読み、malloc した文字列で返す（write）
static char *read_text(void)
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
        int n = line_edit("> ", line, sizeof(line), nullptr, false);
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

// --- コマンド ---------------------------------------------------------

static int cmd_help(int argc, char **argv);
static int cmd_which(int argc, char **argv);
static int cmd_export(int argc, char **argv);
static const char *svar_get(const char *name);
static void svar_unset(const char *name);
static void func_unset(const char *name);
static int cmd_env(int argc, char **argv);

static int cmd_cd(int argc, char **argv)
{
    if (chdir(argc > 1 ? argv[1] : "/") != 0) {
        report_errno(argc > 1 ? argv[1] : "/");
        return 1;
    }
    return 0;
}

static int cmd_pwd(int, char **)
{
    char buf[LINE_MAX_LEN];
    if (!getcwd(buf, sizeof(buf))) {
        report_errno("pwd");
        return 1;
    }
    printf("%s\n", buf);
    return 0;
}

static int cmd_write(int argc, char **argv)
{
    if (argc < 2) {
        printf("usage: write FILE\n");
        return 1;
    }
    char *text = read_text();
    if (!text)
        return 1;   // 取り消し
    FILE *f = fopen(argv[1], "w");
    if (!f) {
        report_errno(argv[1]);
        free(text);
        return 1;
    }
    bool ok = fputs(text, f) >= 0;
    ok = fclose(f) == 0 && ok;
    if (ok)
        printf("%zu bytes written\n", strlen(text));
    else
        report_errno(argv[1]);
    free(text);
    return !ok;
}

// history [-c]: 履歴の一覧（/.shell_history）。-c で消す
static int cmd_history(int argc, char **argv)
{
    if (argc > 1 && !strcmp(argv[1], "-c")) {
        line_edit_history_clear();
        return 0;
    }
    int n = line_edit_history_count();
    for (int i = 0; i < n; i++)
        printf("%5d  %s\n", i + 1, line_edit_history_get(i));
    return 0;
}


// exit・logout: telnet・ssh でつないでいるとき、その接続を閉じる（閉じるのはサービス。os/kernel/contap.c）。
// シリアルのコンソール（USB・UART）には終わる先がないので、何もしない

static int last_status;     // $?（最後に動かしたパイプライン・コマンドの置き換えの終了の値）
static bool ret_pending;        // return が呼ばれた
static int ret_status;
static bool interactive;        // 端末で打ち込んでいるシェル（sh -c・スクリプトでない）
static bool outermost;          // カーネルが動かし続けるシェル（argv[0] が -sh）。exit では終わらない
static bool exit_pending;       // 入れ子のシェルの中で exit が呼ばれた（その入れ子を終える）
static int exit_status;
static int nest;                // system()・sh・$(...)・ssh の exec の入れ子の深さ
static int subshell_depth;      // ( … ) の深さ

// 入れ子のシェルの終わり: exit が呼ばれていたら、その値にして印を消す
static int take_exit(int status)
{
    if (!exit_pending)
        return status;
    exit_pending = false;
    return exit_status;
}


static int cmd_exit(int argc, char **argv)
{
    if (!interactive || !outermost || nest > 0 || subshell_depth > 0) {
        // 入れ子のシェル（ssh の exec の行、system()、sh FILE・sh -c、$(...)、( … )）の中: そのシェルを終わらせ、
        // その終了の値にする（ssh host 'exit 3'・system("exit 3")・sh -c 'exit 3' は 3。bash と同じ。2026-11-27 に
        // system()・sh・$(...)・( … ) も。前は「system console」と出して 0 だった）
        exit_status = argc > 1 ? atoi(argv[1]) & 0xFF : last_status;
        exit_pending = true;
        return exit_status;
    }
    if (monocs_console_logout())
        printf("logout\n");
    else
        printf("exit: this is the system console (exit closes a telnet or ssh session)\n");
    return 0;
}

static int cmd_unset(int argc, char **argv);
static int cmd_true(int, char **) { return 0; }
static int cmd_false(int, char **) { return 1; }
static int cmd_timeout(int argc, char **argv);
static int cmd_test(int argc, char **argv);
static int cmd_local(int argc, char **argv);
static int cmd_return(int argc, char **argv);
static int cmd_shift(int argc, char **argv);
static int cmd_set(int argc, char **argv);
static int cmd_source(int argc, char **argv);
static int cmd_eval(int argc, char **argv);
static int cmd_sh(int argc, char **argv);
static int cmd_break(int argc, char **argv);
static int cmd_continue(int argc, char **argv);

// シェルの組み込みのコマンド（シェルの言語・状態のもの）。カーネルのコマンドは os/kernel/kcmd.c の kcmd_table
static const KCmd commands[] = {

    { "cd",       cmd_cd,       H_FILE, "cd [DIR]", "フォルダを移る", "DIR を省くと /" },
    { "pwd",      cmd_pwd,      H_FILE, "pwd", "今のフォルダ", nullptr },
    { "write",    cmd_write,    H_FILE, "write FILE", "打ち込んだ内容をファイルに書く", nullptr },

    { "help",     cmd_help,     H_SHELL, "help [NAME]", "コマンドの一覧・NAME の詳しい説明", nullptr },
    { "history",  cmd_history,  H_SHELL, "history [-c]", "打ったコマンドの履歴（-c で消す）", nullptr },
    { "which",    cmd_which,    H_SHELL, "which NAME...", "組み込みか、どこのアプリか", nullptr },
    { "export",   cmd_export,   H_SHELL, "export NAME=VALUE...", "環境変数を決める",
      "電源を切ると消える。残すなら /root/.profile に書く" },
    { "env",      cmd_env,      H_SHELL, "env [-i] [-u N] [N=V]... [CMD]", "環境変数の一覧・変えて動かす", nullptr },
    { "unset",    cmd_unset,    H_SHELL, "unset [-f] NAME...", "変数（-f は関数）を消す", nullptr },
    { "set",      cmd_set,      H_SHELL, "set [-- ARG...]", "変数の一覧・位置の引数を変える", nullptr },
    { "sh",       cmd_sh,       H_SHELL, "sh [FILE [ARG...] | -c CMD]", "別のシェルとして動かす", "引数がなければ、対話のシェルを開く（exit で戻る）" },
    { "source",   cmd_source,   H_SHELL, "source FILE [ARG...]", "今のシェルで動かす（. も同じ）", nullptr },
    { ".",        cmd_source,   H_NONE, nullptr, nullptr, nullptr },
    { "eval",     cmd_eval,     H_SHELL, "eval [ARG...]", "引数をつないで、1 つの文として動かす", nullptr },
    { "test",     cmd_test,     H_SHELL, "test EXPR | [ EXPR ]", "条件を調べる（真なら 0）",
      "-e -f -d -s -n -z、= !=、-eq -ne -lt -le -gt -ge、! -a -o" },
    { "[",        cmd_test,     H_NONE, nullptr, nullptr, nullptr },
    { "true",     cmd_true,     H_SHELL, "true | false", "終了の値 0・1 で終わる（: は true と同じ）", nullptr },
    { ":",        cmd_true,     H_NONE, nullptr, nullptr, nullptr },
    { "false",    cmd_false,    H_NONE, nullptr, nullptr, nullptr },
    { "timeout",  cmd_timeout,  H_SHELL, "timeout [-s SIG] [-k DUR] DUR CMD...", "時間を過ぎたら止める（124）",
      "DUR は秒（m・h・d も）。--preserve-status・-v も GNU と同じ" },
    { "local",    cmd_local,    H_SHELL, "local NAME[=値]...", "関数の中だけの変数", nullptr },
    { "return",   cmd_return,   H_SHELL, "return [N]", "関数から戻る", nullptr },
    { "shift",    cmd_shift,    H_SHELL, "shift [N]", "位置の引数（$1…）をずらす", nullptr },
    { "break",    cmd_break,    H_SHELL, "break [N] | continue [N]", "繰り返しを抜ける・次へ", nullptr },
    { "continue", cmd_continue, H_NONE, nullptr, nullptr, nullptr },
    { "exit",     cmd_exit,     H_SHELL, "exit", "telnet・ssh の接続を閉じる（logout も同じ）", nullptr },
    { "logout",   cmd_exit,     H_NONE, nullptr, nullptr, nullptr },


};



// ---- PATH のアプリ（Linux と同じ）----
// 組み込みのコマンドにない名前は、環境変数 PATH のディレクトリから順に探して動かす:
//   名前 → ディレクトリ/名前（フォルダのアプリ・実行ファイル）か ディレクトリ/名前.c
// 既定の PATH は /root/apps:/usr/bin（自分のものが先。同じ名前なら自分のものが使われる）。
// 組み込みのコマンドがいちばん先（同じ名前のアプリは隠れる）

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

// 実行ファイル（cc -o が作るもの。先頭の印 MONOCSX。FAT には実行の許可の印がない）
static bool is_executable(const char *path)
{
    struct stat st;
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode))
        return false;
    FILE *f = fopen(path, "rb");
    if (!f)
        return false;
    char m[8];
    bool ok = fread(m, 1, 8, f) == 8 && !memcmp(m, "MONOCSX", 8);
    fclose(f);
    return ok;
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
    if (stat(f->path, &st) == 0 && (S_ISDIR(st.st_mode) || (S_ISREG(st.st_mode) && is_executable(f->path))))
        return true;    // アプリのフォルダか、実行ファイル
    snprintf(f->path, f->size, "%s/%s.c", dir, f->name);
    return stat(f->path, &st) == 0 && S_ISREG(st.st_mode);
}

// / を含む名前（/root/apps/mi、./tool、sub/app）は PATH を探さず、その場所を動かす（Linux と同じ）: アプリのフォルダ、
// .c のファイル、実行ファイル、Makefile のプログラム、名前に .c を足したファイルの順。Makefile のプログラムは、
// Linux で make した後にソースのフォルダの中のプログラムを動かす形（./mi）: そのフォルダの Makefile が作る
// プログラムの名前なら、フォルダを動かす（.monocs-plan。monocs_program_name）。同じ名前の .c（Lua の lua.c）より先
static bool find_path_app(const char *name, char *path, size_t size)
{
    struct stat st;
    if (stat(name, &st) == 0) {
        size_t n = strlen(name);
        if (!S_ISDIR(st.st_mode) && (n < 2 || strcmp(name + n - 2, ".c")) && !is_executable(name))
            return false;   // C のソースでも実行ファイルでもないファイル
        snprintf(path, size, "%s", name);
        return true;
    }
    const char *slash = strrchr(name, '/');
    char dir[LINE_MAX_LEN], prog[128];
    if (slash == name)
        snprintf(dir, sizeof dir, "/");
    else
        snprintf(dir, sizeof dir, "%.*s", (int)(slash - name), name);
    if (slash[1] && monocs_program_name(dir, prog, sizeof prog) && !strcmp(prog, slash + 1)) {
        snprintf(path, size, "%s", dir);
        return true;
    }
    snprintf(path, size, "%s.c", name);
    return stat(path, &st) == 0 && !S_ISDIR(st.st_mode);
}

static bool find_app(const char *name, char *path, size_t size)
{
    if (!name[0])
        return false;
    if (strchr(name, '/'))
        return find_path_app(name, path, size);
    FindApp f = {name, path, size};
    return for_each_path(find_in, &f);
}

// ---- PATH のアプリの一覧（Tab の補完と help）----
#define MAX_APPS        512     // Tab の補完と help に出すコマンドの名前（128 では、それより後を黙って出さなかった）

static char app_names[MAX_APPS][64];
static int napps;


static bool add_apps_in(const char *dir, void *)
{
    DIR *d = opendir(dir);
    if (!d)
        return false;
    struct dirent *e;
    while ((e = readdir(d)) && napps < MAX_APPS) {
        char name[32];
        size_t n = strlen(e->d_name);
        if (e->d_name[0] == '.')
            continue;
        if (e->d_type == DT_DIR && n < sizeof(name))
            snprintf(name, sizeof(name), "%s", e->d_name);
        else if (n > 2 && n - 2 < sizeof(name) && !strcmp(e->d_name + n - 2, ".c"))
            snprintf(name, sizeof(name), "%.*s", (int)(n - 2), e->d_name);
        else
            continue;
        bool dup = false;
        for (int i = 0; i < napps && !dup; i++)
            dup = !strcmp(app_names[i], name);
        if (dup)
            continue;
        int i = napps;
        while (i > 0 && strcmp(app_names[i - 1], name) > 0) {
            memcpy(app_names[i], app_names[i - 1], sizeof(app_names[0]));
            i--;
        }
        memcpy(app_names[i], name, sizeof(name));
        napps++;
    }
    closedir(d);
    return false;
}

// PATH のアプリの一覧を読み直す（名前の順。同じ名前は 1 つ）
static void load_apps(void)
{
    napps = 0;
    for_each_path(add_apps_in, nullptr);
}

// 補完に使うコマンドの名前（bin/sh/lineedit.c）: 組み込みのコマンド、続けて PATH のアプリ
#define NSHELL_CMDS ((int)(sizeof(commands) / sizeof(commands[0])))

// 組み込みのコマンドの通し番号: シェルのもの、続けてカーネルのもの（monocs_kcmd_list。os/kernel/kcmd.c）
static const KCmd *kcmds;
static int nkcmds;

static int ncmds(void)
{
    if (!kcmds)
        kcmds = monocs_kcmd_list(&nkcmds);
    return NSHELL_CMDS + nkcmds;
}

static const KCmd *cmd_at(int i)
{
    ncmds();
    return i < NSHELL_CMDS ? &commands[i] : &kcmds[i - NSHELL_CMDS];
}

static int find_builtin(const char *name)
{
    for (int i = 0; i < ncmds(); i++)
        if (!strcmp(name, cmd_at(i)->name))
            return i;
    return -1;
}

static int cmd_which(int argc, char **argv)
{
    int status = 0;
    for (int i = 1; i < argc; i++) {
        char path[LINE_MAX_LEN];
        if (find_builtin(argv[i]) >= 0)
            printf("%s: shell built-in command\n", argv[i]);
        else if (find_app(argv[i], path, sizeof(path)))
            printf("%s\n", path);
        else {
            fprintf(stderr, "which: no %s in (built-in commands, PATH=%s)\n", argv[i],
                    getenv("PATH") ? getenv("PATH") : "");
            status = 1;
        }
    }
    return status;
}

static const char *command_name(int i)
{
    int nc = ncmds();
    if (i < nc)
        return cmd_at(i)->name;
    if (i == nc)
        load_apps();    // 補完のたびに読み直す（アプリを足したらすぐ出る）
    return i - nc < napps ? app_names[i - nc] : nullptr;
}

// export NAME=VALUE...: 環境変数を設定する（PATH など。電源を切ると消えるので、残すなら /.profile に書く）
static int cmd_export(int argc, char **argv)
{
    if (argc == 1)
        return cmd_env(argc, argv);
    int status = 0;
    for (int i = 1; i < argc; i++) {
        char *eq = strchr(argv[i], '=');
        if (eq == argv[i]) {
            fprintf(stderr, "export: '%s': not a valid identifier\n", argv[i]);
            status = 1;
            continue;
        }
        if (!eq) {
            // export NAME: シェルの変数（NAME=値 だけの行で作ったもの）を環境変数にする（bash と同じ）
            const char *v = svar_get(argv[i]);
            if (v) {
                setenv(argv[i], v, 1);
                svar_unset(argv[i]);
            }
            continue;
        }
        *eq = '\0';
        if (setenv(argv[i], eq + 1, 1) != 0) {
            report_errno("export");
            status = 1;
        }
        svar_unset(argv[i]);
        *eq = '=';
    }
    return status;
}

// unset NAME...: 環境変数を消す（bash の unset と同じ。-v は変数の意味で受け付ける。関数（-f）はない）
static int cmd_unset(int argc, char **argv)
{
    int status = 0;
    bool funcs_only = false;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-v"))
            continue;
        if (!strcmp(argv[i], "-f")) {
            funcs_only = true;
            continue;
        }
        if (funcs_only) {
            func_unset(argv[i]);
            continue;
        }
        if (argv[i][0] == '-' || strchr(argv[i], '=')) {
            fprintf(stderr, "unset: '%s': not a valid identifier\n", argv[i]);
            status = 1;
            continue;
        }
        unsetenv(argv[i]);
        svar_unset(argv[i]);
    }
    return status;
}

// timeout [-s SIG] [-k DUR] [--preserve-status] [-v] DURATION CMD...（GNU の timeout と同じ書き方）。
// 期限を過ぎたら、アプリ（run・PATH のアプリ・system() の子）に SIG（既定 TERM）を届ける: 関数を登録して
// いればその関数（コア 0 が待つところで呼ぶので、待たずに計算し続けるアプリには届かない。-k を付ける）、無視なら
// そのまま、既定の動き（終わる）なら Ctrl-C と同じしくみで止める。-s KILL と、-k DUR を過ぎたときは必ず止める。
// 組み込みのコマンドは止めない。期限を過ぎたら 124（--preserve-status なら、そのコマンドの終了の値）
static bool parse_duration(const char *s, double *sec)
{
    char *end;
    double v = strtod(s, &end);
    if (end == s || v < 0)
        return false;
    if (*end == 'm')
        v *= 60, end++;
    else if (*end == 'h')
        v *= 3600, end++;
    else if (*end == 'd')
        v *= 86400, end++;
    else if (*end == 's')
        end++;
    if (*end)
        return false;
    *sec = v;
    return true;
}

// シグナルの名前（TERM・SIGTERM・15）。わからなければ -1
static int signal_number(const char *s)
{
    static const struct {
        const char *name;
        int sig;
    } names[] = {
        {"HUP", SIGHUP}, {"INT", SIGINT}, {"QUIT", SIGQUIT}, {"ABRT", SIGABRT}, {"KILL", SIGKILL},
        {"USR1", SIGUSR1}, {"SEGV", SIGSEGV}, {"USR2", SIGUSR2}, {"PIPE", SIGPIPE}, {"ALRM", SIGALRM},
        {"TERM", SIGTERM}, {"CHLD", SIGCHLD}, {"CONT", SIGCONT}, {"WINCH", SIGWINCH},
    };
    if (*s >= '0' && *s <= '9') {
        char *end;
        long v = strtol(s, &end, 10);
        return *end || v <= 0 || v >= NSIG ? -1 : (int)v;
    }
    if (!strncasecmp(s, "SIG", 3))
        s += 3;
    for (size_t i = 0; i < sizeof names / sizeof names[0]; i++)
        if (!strcasecmp(s, names[i].name))
            return names[i].sig;
    return -1;
}

static int cmd_timeout(int argc, char **argv)
{
    bool preserve = false, verbose = false;
    int sig = SIGTERM;
    double kill_after = 0;
    int i = 1;
    for (; i < argc && argv[i][0] == '-' && argv[i][1]; i++) {
        const char *a = argv[i];
        const char *sv = nullptr, *kv = nullptr;
        if (!strcmp(a, "--")) {
            i++;
            break;
        } else if (!strcmp(a, "--preserve-status")) {
            preserve = true;
        } else if (!strcmp(a, "-v") || !strcmp(a, "--verbose")) {
            verbose = true;
        } else if (!strcmp(a, "--foreground")) {
            // 意味がない（端末は 1 つ）
        } else if ((!strcmp(a, "-s") || !strcmp(a, "--signal")) && i + 1 < argc) {
            sv = argv[++i];
        } else if ((!strcmp(a, "-k") || !strcmp(a, "--kill-after")) && i + 1 < argc) {
            kv = argv[++i];
        } else if (!strncmp(a, "--signal=", 9)) {
            sv = a + 9;
        } else if (!strncmp(a, "--kill-after=", 13)) {
            kv = a + 13;
        } else if (a[1] == 's') {
            sv = a + 2;
        } else if (a[1] == 'k') {
            kv = a + 2;
        } else {
            fprintf(stderr, "timeout: invalid option -- '%s'\n", a);
            return 125;
        }
        if (sv && (sig = signal_number(sv)) < 0) {
            fprintf(stderr, "timeout: %s: invalid signal\n", sv);
            return 125;
        }
        if (kv && !parse_duration(kv, &kill_after)) {
            fprintf(stderr, "timeout: invalid time interval '%s'\n", kv);
            return 125;
        }
    }
    double sec;
    if (i >= argc || !parse_duration(argv[i], &sec)) {
        if (i < argc)
            fprintf(stderr, "timeout: invalid time interval '%s'\n", argv[i]);
        else
            fprintf(stderr, "Usage: timeout [OPTION] DURATION COMMAND [ARG]...\n");
        return 125;
    }
    if (++i >= argc) {
        fprintf(stderr, "Usage: timeout [OPTION] DURATION COMMAND [ARG]...\n");
        return 125;
    }
    if (sec == 0)       // 0 は期限なし（GNU と同じ）
        return run_command(argc - i, argv + i);
    if (sec > 1e9)
        sec = 1e9;
    if (kill_after > 1e9)
        kill_after = 1e9;
    int slot = monocs_timeout_push(sec, sig, kill_after);
    if (slot < 0) {
        fprintf(stderr, "timeout: too many nested timeouts\n");
        return 125;
    }
    int status = run_command(argc - i, argv + i);
    bool fired = monocs_timeout_pop(slot);
    if (fired && verbose)
        fprintf(stderr, "timeout: sending signal %d to command '%s'\n", sig, argv[i]);
    return fired && !preserve ? 124 : status;
}



// ---- help（2026-11-27。前は 1 行に書き方と説明を続けて書いていて、列がそろわず、長い行が端末の幅で折り返されて
// 読みづらかった。ユーザーの「help が見づらい」から）: 種類ごとに見出しを付け、書き方の列をそろえ、説明は端末の幅で
// 折り返す（全角は 2 桁）。help NAME で詳しい説明。アプリの名前は ls と同じく上から下へ列に並べる ----

int wcwidth(wchar_t c);     // os/libc/wcwidth.c

// UTF-8 の 1 文字の長さと表示の幅
static int help_char(const char *s, int *width)
{
    unsigned char c = (unsigned char)*s;
    int l = c < 0x80 ? 1 : c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC0 ? 2 : 1;
    unsigned cp = l == 1 ? c : (unsigned)(c & (0x3F >> (l - 1)));
    for (int k = 1; k < l; k++) {
        if (((unsigned char)s[k] & 0xC0) != 0x80) {
            l = k;
            break;
        }
        cp = cp << 6 | ((unsigned char)s[k] & 0x3F);
    }
    int w = wcwidth((wchar_t)cp);
    *width = w < 0 ? 1 : w;
    return l;
}

static int help_width(const char *s)
{
    int total = 0, w;
    while (*s) {
        s += help_char(s, &w);
        total += w;
    }
    return total;
}

static int help_cols(void)
{
    int cols = term_cols();     // パイプ（help | less）でも端末の幅に合わせる
    return cols < 40 ? 40 : cols > 160 ? 160 : cols;
}

// text を今の桁 col から書き、cols 桁で折り返す（続きの行は indent 桁から）。行の半分より先に区切りやすいところ
// （空白・、・。・）の後）があれば、そこで折り返す
static void help_wrap(const char *text, int col, int indent, int cols)
{
    const char *p = text;
    while (*p) {
        int avail = cols - 1 - col, w = 0, cw;
        const char *q = p, *brk = nullptr;
        while (*q) {
            int l = help_char(q, &cw);
            if (w + cw > avail)
                break;
            w += cw;
            q += l;
            // 区切りで折り返すのは、行の半分より先のときだけ（手前すぎると、短い行が並んで読みにくい）
            if (w * 2 >= avail &&
                (q[-1] == ' ' || !strncmp(q - l, "、", 3) || !strncmp(q - l, "。", 3) || !strncmp(q - l, "）", 3)))
                brk = q;
        }
        const char *end = *q && brk && brk > p ? brk : q;
        if (end == p)                   // 1 文字も入らない（ふつうは起きない）
            end = p + help_char(p, &cw);
        const char *e = end;
        while (e > p && e[-1] == ' ')
            e--;
        fwrite(p, 1, (size_t)(e - p), stdout);
        putchar('\n');
        p = end;
        while (*p == ' ')
            p++;
        if (*p)
            printf("%*s", indent, "");
        col = indent;
    }
}

static int help_entry(int i)
{
    if (cmd_at(i)->usage)
        return i;
    for (int k = 0; k < ncmds(); k++)
        if (cmd_at(k)->fn == cmd_at(i)->fn && cmd_at(k)->usage)
            return k;
    return -1;
}

static int help_one(const char *name)
{
    int i = find_builtin(name), cols = help_cols();
    if (i >= 0 && (i = help_entry(i)) >= 0) {
        printf("%s\n    ", cmd_at(i)->usage);
        help_wrap(cmd_at(i)->desc, 4, 4, cols);
        if (cmd_at(i)->detail) {
            printf("    ");
            help_wrap(cmd_at(i)->detail, 4, 4, cols);
        }
        return 0;
    }
    char path[LINE_MAX_LEN];
    if (find_app(name, path, sizeof(path))) {
        printf("%s: アプリ（%s）。使い方は %s --help で出るものが多い\n", name, path, name);
        return 0;
    }
    fprintf(stderr, "help: %s: no such command\n", name);
    return 1;
}

static int cmd_help(int argc, char **argv)
{
    if (argc > 1) {
        int status = 0;
        for (int i = 1; i < argc; i++)
            status |= help_one(argv[i]);
        return status;
    }
    int n = ncmds(), cols = help_cols();
    bool color = isatty(1);
    // 書き方の列の幅: 長すぎるもの（30 桁より上）は数えず、そのものは説明を次の行に
    int ucol = 0;
    for (int i = 0; i < n; i++) {
        int w = cmd_at(i)->usage ? help_width(cmd_at(i)->usage) : 0;
        if (w <= 30 && w > ucol)
            ucol = w;
    }
    int desc_col = 2 + ucol + 2;
    for (int g = 1; g < H_GROUPS; g++) {
        printf(color ? "\n\x1b[1m%s\x1b[0m\n" : "\n%s\n", monocs_kcmd_group(g));
        for (int i = 0; i < n; i++) {
            if (cmd_at(i)->group != g || !cmd_at(i)->usage)
                continue;
            int w = help_width(cmd_at(i)->usage);
            printf("  %s", cmd_at(i)->usage);
            if (w > ucol) {
                printf("\n%*s", desc_col, "");
            } else {
                printf("%*s", desc_col - 2 - w, "");
            }
            help_wrap(cmd_at(i)->desc, desc_col, desc_col, cols);
        }
    }
    load_apps();
    if (napps) {
        const char *path = getenv("PATH") ? getenv("PATH") : "";
        printf(color ? "\n\x1b[1mアプリ（PATH=%s。名前だけで動かせる）\x1b[0m\n" : "\nアプリ（PATH=%s。名前だけで動かせる）\n",
               path);
        int cw = 0;
        for (int i = 0; i < napps; i++) {
            int w = help_width(app_names[i]);
            if (w > cw)
                cw = w;
        }
        cw += 2;
        int per = (cols - 2) / cw;
        if (per < 1)
            per = 1;
        int rows = (napps + per - 1) / per;
        for (int r = 0; r < rows; r++) {
            printf("  ");
            for (int c = 0; c < per; c++) {
                int i = c * rows + r;
                if (i >= napps)
                    break;
                fputs(app_names[i], stdout);
                if (c == per - 1 || (c + 1) * rows + r >= napps)
                    break;
                printf("%*s", cw - help_width(app_names[i]), "");
            }
            putchar('\n');
        }
    }
    printf("\nhelp NAME で詳しい説明。実行中のプログラムは Ctrl-C で止められます\n");
    return 0;
}

// ---- 行の実行: 引用符、展開、リダイレクト（> >> <）、パイプ（|）、if・for・while ----
// 書き方は bash（POSIX の sh）に合わせる。違うところは docs/programming-guide.md の 3.2。
// 1. 切り分け（tokenize_line）: 語と演算子に分ける。引用符を外し、展開するところに印（M_*）を付ける。
//    '...' はそのまま、"..." は \" \\ \$ \` を解いて $ の展開だけをする。外の \ は次の 1 文字をそのまま。
//    語の頭の # から行の終わりまでは注釈。改行は ; と同じ区切り（if・for などの中でも）。
// 2. 構文（parse_*）: 語の並びを木（Node）にする。if・then・elif・else・fi・for・in・do・done・while・until・!
//    は、コマンドの頭の、引用符のない語のときだけ予約語。閉じていなければ「続きがいる」（シェルは "> " で続きを読む）。
// 3. 実行（exec_node）: 単純なコマンドは、動かす直前に展開する（false; echo $? が 1）:
//    $NAME・${NAME}・${NAME:-語} などの形・${#NAME}・$?・$1〜$9（空）・$(...)・`...`・$((計算))。
//    引用符の外で展開した値は空白で語に分け直し、そのあと引用符の外の * ? [...] をファイル名に展開する
//    （合うものがなければそのまま）。代入の形の語（NAME=値）とリダイレクトの行き先は、分けず、展開もしない。
//    コマンドの前の NAME=値 は、そのコマンドの間だけ環境変数。NAME=値 だけなら、シェルの変数（export するまで
//    子には見えない）。
// パイプは一時ファイルを使う（Monocs は同時に 1 つのプログラムしか動かさない。MS-DOS と同じ方式）:
//   a | b | c → a の出力を .pipe0 に書き、b は .pipe0 を読んで .pipe1 に書き、c は .pipe1 を読む。
//   終わったら一時ファイルを消す。stderr はいつも画面

enum { T_WORD, T_PIPE, T_OUT, T_APPEND, T_IN, T_AND, T_OR, T_SEMI, T_DUP, T_NL,
       T_LPAREN, T_RPAREN, T_DSEMI, T_HEREDOC };

typedef struct {
    int kind;
    char *s;
    bool has_exp;   // 展開するもの（変数・置き換え・計算・ファイル名・{a,b}）を含む（印を付けてある。動かす直前に展開する）
    bool assign;    // NAME=値 の形（値は分け直さない。コマンドの頭なら代入）
    bool plain;     // 引用符も \ も展開もない（予約語になれる）
    bool brace;     // 引用符の外の { がある（{a,b}・{1..3} の展開）
    int off, end;   // 元の文の中の位置（関数の本体を文字列で覚えるため）
    int8_t fd, to;      // リダイレクトの番号（[fd]> など）。T_DUP は to の向け先に（-1 なら閉じる）
} Token;

// 語の中の印（打ち込んだ文字には現れない制御文字）。展開は expand_tokens
#define M_VAR    '\x01'     // M_VAR 名前 M_END: 引用符の外の変数（値を空白で語に分け直す）
#define M_END    '\x02'
#define M_QVAR   '\x03'     // M_QVAR 名前 M_END: "..." の中の変数
#define M_CMD    '\x04'     // M_CMD 行 M_CEND: 引用符の外の $(...)・`...`
#define M_QCMD   '\x05'     // M_QCMD 行 M_CEND: "..." の中の $(...)・`...`
#define M_CEND   '\x06'
#define M_QUOTE  '\x07'     // 引用符があった印（幅なし。"" だけの語も、空の語として残す）
#define M_LIT    '\x08'     // 次の 1 文字は引用された * ? [ ] \（ファイル名の展開に使わない）
#define M_PARAM  '\x0e'     // M_PARAM 中身 M_CEND: 引用符の外の ${NAME:-語} などの形
#define M_QPARAM '\x0f'     // M_QPARAM 中身 M_CEND: "..." の中の ${...}
#define M_ARITH  '\x10'     // M_ARITH 式 M_CEND: $((式))
#define HEREDOC_MAX 8       // 1 行のヒアドキュメントの数

#define MAX_TOKENS  512
// 1 つのコマンドの展開した語の数の上限（入れ物は要るだけ広げる。前は 256 で、`ls *.o` が 1,125 個で動かなかった。
// 2026-11-20。Linux は語の数ではなく、引数の合計の大きさ（ARG_MAX、約 2MB）で決まる）
#define MAX_WORDS   65536
#define MAX_STAGES  8
#define MAX_NODES   512

// ---- シェルの変数（export していないもの。NAME=値 だけの行）----

typedef struct {
    char *name, *value;
} ShellVar;
static ShellVar *svars;
static int nsvars, capsvars;

static int svar_find(const char *name)
{
    for (int i = 0; i < nsvars; i++)
        if (!strcmp(svars[i].name, name))
            return i;
    return -1;
}

static const char *svar_get(const char *name)
{
    int i = svar_find(name);
    return i >= 0 ? svars[i].value : nullptr;
}

static void svar_unset(const char *name)
{
    int i = svar_find(name);
    if (i < 0)
        return;
    free(svars[i].name);
    free(svars[i].value);
    svars[i] = svars[--nsvars];
}

static void svar_set(const char *name, const char *value)
{
    int i = svar_find(name);
    if (i >= 0) {
        char *v = strdup(value);
        if (v) {
            free(svars[i].value);
            svars[i].value = v;
        }
        return;
    }
    if (nsvars == capsvars) {
        int cap = capsvars ? capsvars * 2 : 8;
        ShellVar *p = realloc(svars, (size_t)cap * sizeof *p);
        if (!p)
            return;
        svars = p;
        capsvars = cap;
    }
    char *n = strdup(name), *v = strdup(value);
    if (!n || !v) {
        free(n);
        free(v);
        return;
    }
    svars[nsvars++] = (ShellVar){n, v};
}

// ---- 関数（NAME() { …; }）と位置の引数（$1・$#・$@）----
// 関数は本体の文字列で覚え、呼ぶたびに読み直す（定義した行が終わっても使えるように）

typedef struct {
    char *name, *body;
} ShellFunc;
static ShellFunc *funcs;
static int nfuncs, capfuncs;
static char **pos_argv;         // 位置の引数（$1 から。malloc した文字列）
static int pos_argc;
static int func_depth;          // 動いている関数の深さ

static int func_find(const char *name)
{
    for (int i = 0; i < nfuncs; i++)
        if (!strcmp(funcs[i].name, name))
            return i;
    return -1;
}

static void func_unset(const char *name)
{
    int i = func_find(name);
    if (i < 0)
        return;
    free(funcs[i].name);
    free(funcs[i].body);
    funcs[i] = funcs[--nfuncs];
}

static void func_set(const char *name, const char *body, size_t len)
{
    char *b = strndup(body, len);
    if (!b)
        return;
    int i = func_find(name);
    if (i >= 0) {
        free(funcs[i].body);
        funcs[i].body = b;
        return;
    }
    if (nfuncs == capfuncs) {
        int cap = capfuncs ? capfuncs * 2 : 8;
        ShellFunc *p = realloc(funcs, (size_t)cap * sizeof *p);
        if (!p) {
            free(b);
            return;
        }
        funcs = p;
        capfuncs = cap;
    }
    char *n = strdup(name);
    if (!n) {
        free(b);
        return;
    }
    funcs[nfuncs++] = (ShellFunc){n, b};
}

static void pos_free(char **v, int n)
{
    for (int i = 0; i < n; i++)
        free(v[i]);
    free(v);
}

// 位置の引数を argv[0..argc-1] の写しにする（前のものは *old・*oldc に渡す。NULL なら捨てる）
static void pos_set(int argc, char **argv, char ***old, int *oldc)
{
    char **v = argc ? calloc((size_t)argc, sizeof(char *)) : nullptr;
    int n = 0;
    for (int i = 0; v && i < argc; i++)
        if ((v[i] = strdup(argv[i])))
            n++;
    if (old) {
        *old = pos_argv;
        *oldc = pos_argc;
    } else {
        pos_free(pos_argv, pos_argc);
    }
    pos_argv = v;
    pos_argc = v ? n : 0;
}

// 入れ子（system()・$(...)）の前後: シェルの変数と環境変数を控えて、終わったら戻す（子の変更を残さない）。
// system() の子には、export していない変数は見えない（Linux の sh -c と同じ）
typedef struct {
    ShellVar *vars;
    int n, cap;
    char **env;     // 環境変数の写し（NAME=値。NULL で終わる）。控えないときは NULL
    ShellFunc *funcs;   // 関数（$(...) と ( … ) では写しを渡す。system() の子には見せない）
    int nf, capf;
    char **pos;         // 位置の引数
    int npos;
} ShellSaved;

static void shell_save(ShellSaved *s, bool keep_vars, bool env)
{
    s->funcs = funcs;
    s->nf = nfuncs;
    s->capf = capfuncs;
    funcs = nullptr;
    nfuncs = capfuncs = 0;
    if (keep_vars)
        for (int i = 0; i < s->nf; i++)
            func_set(s->funcs[i].name, s->funcs[i].body, strlen(s->funcs[i].body));
    s->pos = pos_argv;
    s->npos = pos_argc;
    pos_argv = nullptr;
    pos_argc = 0;
    if (keep_vars)
        pos_set(s->npos, s->pos, nullptr, nullptr);
    s->vars = svars;
    s->n = nsvars;
    s->cap = capsvars;
    s->env = nullptr;
    if (keep_vars) {        // $(...) の中では見える: 写しを渡す
        svars = nullptr;
        nsvars = capsvars = 0;
        for (int i = 0; i < s->n; i++)
            svar_set(s->vars[i].name, s->vars[i].value);
    } else {
        svars = nullptr;
        nsvars = capsvars = 0;
    }
    if (env) {
        extern char **environ;
        int n = 0;
        while (environ && environ[n])
            n++;
        s->env = calloc((size_t)n + 1, sizeof(char *));
        for (int i = 0; s->env && i < n; i++)
            s->env[i] = strdup(environ[i]);
    }
}

static void shell_restore(ShellSaved *s)
{
    while (nfuncs > 0)
        func_unset(funcs[0].name);
    free(funcs);
    funcs = s->funcs;
    nfuncs = s->nf;
    capfuncs = s->capf;
    pos_free(pos_argv, pos_argc);
    pos_argv = s->pos;
    pos_argc = s->npos;
    while (nsvars > 0)
        svar_unset(svars[0].name);
    free(svars);
    svars = s->vars;
    nsvars = s->n;
    capsvars = s->cap;
    if (s->env) {
        extern char **environ;
        // 今の名前をすべて消してから、控えを戻す（unsetenv は environ を詰めるので、名前は先に写す）
        int n = 0;
        while (environ && environ[n])
            n++;
        char **names = calloc((size_t)n + 1, sizeof(char *));
        for (int i = 0; names && i < n; i++)
            names[i] = strndup(environ[i], strcspn(environ[i], "="));
        for (int i = 0; names && i < n; i++) {
            unsetenv(names[i]);
            free(names[i]);
        }
        free(names);
        for (int i = 0; s->env[i]; i++) {
            char *eq = strchr(s->env[i], '=');
            if (eq) {
                *eq = '\0';
                setenv(s->env[i], eq + 1, 1);
            }
            free(s->env[i]);
        }
        free(s->env);
        s->env = nullptr;
    }
}

static void env_clear_all(void)
{
    extern char **environ;
    int n = 0;
    while (environ && environ[n])
        n++;
    char **names = calloc((size_t)n + 1, sizeof(char *));
    for (int i = 0; names && i < n; i++)
        names[i] = strndup(environ[i], strcspn(environ[i], "="));
    for (int i = 0; names && i < n; i++) {
        unsetenv(names[i]);
        free(names[i]);
    }
    free(names);
}


// env [-i] [-u NAME]... [NAME=VALUE]... [COMMAND [ARG]...]（GNU の env と同じ書き方。2026-11-20、Lua の main.lua）:
// 環境変数を変えて COMMAND を動かし、終わったらシェルの環境変数を戻す。COMMAND がなければ一覧を出す。
// シェルの関数・export していない変数は COMMAND に見せない（env は外のコマンドなので）
static int cmd_env(int argc, char **argv)
{
    ShellSaved saved;
    shell_save(&saved, false, true);
    int status = 0, i = 1;
    for (; i < argc; i++) {
        const char *a = argv[i];
        if (!strcmp(a, "-i") || !strcmp(a, "-") || !strcmp(a, "--ignore-environment")) {
            env_clear_all();
        } else if (!strcmp(a, "-u") || !strcmp(a, "--unset")) {
            if (i + 1 >= argc) {
                fprintf(stderr, "env: option requires an argument -- 'u'\n");
                status = 125;
                goto out;
            }
            unsetenv(argv[++i]);
        } else if (!strncmp(a, "--unset=", 8)) {
            unsetenv(a + 8);
        } else if (!strncmp(a, "-u", 2)) {
            unsetenv(a + 2);
        } else if (!strcmp(a, "--")) {
            i++;
            break;
        } else if (a[0] == '-' && a[1]) {
            fprintf(stderr, "env: invalid option -- '%s'\n", a + 1);
            status = 125;
            goto out;
        } else {
            break;
        }
    }
    for (; i < argc; i++) {
        char *eq = strchr(argv[i], '=');
        if (!eq || eq == argv[i])
            break;
        *eq = '\0';
        setenv(argv[i], eq + 1, 1);
        *eq = '=';
    }
    if (i == argc) {
        extern char **environ;
        for (char **e = environ; e && *e; e++)
            printf("%s\n", *e);
    } else {
        status = run_command(argc - i, argv + i);
    }
out:
    shell_restore(&saved);
    return status;
}

// ---- 切り分け ----

static bool name_start(char c)
{
    return c == '_' || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

static bool name_char(char c)
{
    return name_start(c) || (c >= '0' && c <= '9');
}

static bool glob_char(char c)
{
    return c == '*' || c == '?' || c == '[';
}

// NAME=... の形か（名前の前後に引用符・印がない）
static bool is_assignment(const char *s)
{
    if (!name_start(*s))
        return false;
    while (name_char(*s))
        s++;
    return *s == '=';
}

static bool quiet_errors;   // 書き方の誤りを表示しない（続きがいるかを調べるとき）

static void syntax_error(const char *fmt, const char *arg)
{
    if (!quiet_errors) {
        fprintf(stderr, "syntax error: ");
        fprintf(stderr, fmt, arg);
        fprintf(stderr, "\n");
    }
}

#define TOK_ERROR       (-1)    // 書き方の誤り
#define TOK_INCOMPLETE  (-2)    // 引用符などが閉じていない（続きがいる）

static bool put(char *words, size_t *w, size_t wsize, char c)
{
    if (*w + 1 >= wsize)
        return false;
    words[(*w)++] = c;
    return true;
}

// 引用符の中を飛ばす（p は ' か " を指す）。閉じていなければ NULL
static const char *skip_quote(const char *p)
{
    if (*p == '\'') {
        const char *q = strchr(p + 1, '\'');
        return q ? q + 1 : nullptr;
    }
    for (p++; *p && *p != '"'; p++)
        if (*p == '\\' && p[1])
            p++;
    return *p ? p + 1 : nullptr;
}

// $( の次から、対応する ) を探す（中の引用符・入れ子の括弧も見る）。見つからなければ NULL
static const char *paren_end(const char *p)
{
    int depth = 1;
    while (*p) {
        if (*p == '\'' || *p == '"') {
            p = skip_quote(p);
            if (!p)
                return nullptr;
            continue;
        }
        if (*p == '\\' && p[1]) {
            p += 2;
            continue;
        }
        if (*p == '(')
            depth++;
        else if (*p == ')' && --depth == 0)
            return p;
        p++;
    }
    return nullptr;
}

// ${ の次から、対応する } を探す
static const char *brace_end(const char *p)
{
    int depth = 1;
    while (*p) {
        if (*p == '\'' || *p == '"') {
            p = skip_quote(p);
            if (!p)
                return nullptr;
            continue;
        }
        if (*p == '\\' && p[1]) {
            p += 2;
            continue;
        }
        if (p[0] == '$' && p[1] == '{') {
            depth++;
            p += 2;
            continue;
        }
        if (*p == '}' && --depth == 0)
            return p;
        p++;
    }
    return nullptr;
}

// $(( の次から、閉じる )) を探す（その最初の ) を返す）
static const char *arith_end(const char *p)
{
    int depth = 0;
    for (; *p; p++) {
        if (*p == '(')
            depth++;
        else if (*p == ')') {
            if (depth == 0)
                return p[1] == ')' ? p : nullptr;
            depth--;
        }
    }
    return nullptr;
}

// 印 mark、p から e の手前まで、M_CEND を書く
static bool put_raw(char *words, size_t *w, size_t wsize, char mark, const char *p, const char *e)
{
    if (!put(words, w, wsize, mark))
        return false;
    for (; p < e; p++)
        if (!put(words, w, wsize, *p))
            return false;
    return put(words, w, wsize, M_CEND);
}

// *pp が指す $ か ` を読む。展開するものなら印を words に書いて 1、ただの $ なら 0、誤りは TOK_ERROR・TOK_INCOMPLETE
static int scan_dollar(const char **pp, char *words, size_t *w, size_t wsize, bool quoted)
{
    const char *p = *pp;
    if (*p == '`') {
        // `...`: 中の \` \\ \$ を解く（bash と同じ）
        if (!put(words, w, wsize, quoted ? M_QCMD : M_CMD))
            return TOK_ERROR;
        for (p++; *p && *p != '`'; p++) {
            if (*p == '\\' && (p[1] == '`' || p[1] == '\\' || p[1] == '$'))
                p++;
            if (!put(words, w, wsize, *p))
                return TOK_ERROR;
        }
        if (!*p)
            return TOK_INCOMPLETE;
        *pp = p + 1;
        return put(words, w, wsize, M_CEND) ? 1 : TOK_ERROR;
    }
    p++;
    if (p[0] == '(' && p[1] == '(') {
        const char *e = arith_end(p + 2);
        if (!e)
            return TOK_INCOMPLETE;
        if (!put_raw(words, w, wsize, M_ARITH, p + 2, e))
            return TOK_ERROR;
        *pp = e + 2;
        return 1;
    }
    if (*p == '(') {
        const char *e = paren_end(p + 1);
        if (!e)
            return TOK_INCOMPLETE;
        if (!put_raw(words, w, wsize, quoted ? M_QCMD : M_CMD, p + 1, e))
            return TOK_ERROR;
        *pp = e + 1;
        return 1;
    }
    if (*p == '{') {
        const char *e = brace_end(p + 1);
        if (!e)
            return TOK_INCOMPLETE;
        const char *n = p + 1;
        bool simple = false;     // ${NAME}・${?}・${#}・${10} などは $NAME と同じ
        if (n + 1 == e && strchr("?#@*$!0", *n))
            simple = true;
        else if (*n >= '0' && *n <= '9') {
            const char *q = n;
            while (q < e && *q >= '0' && *q <= '9')
                q++;
            simple = q == e;
        } else if (name_start(*n)) {
            const char *q = n;
            while (q < e && name_char(*q))
                q++;
            simple = q == e;
        }
        if (n == e) {
            syntax_error("bad substitution%s", "");
            return TOK_ERROR;
        }
        if (simple) {
            if (!put_raw(words, w, wsize, quoted ? M_QVAR : M_VAR, n, e))
                return TOK_ERROR;
            words[*w - 1] = M_END;
        } else if (!put_raw(words, w, wsize, quoted ? M_QPARAM : M_PARAM, n, e)) {
            return TOK_ERROR;
        }
        *pp = e + 1;
        return 1;
    }
    const char *name = p, *end;
    if (*p && (strchr("?#@*$!", *p) || (*p >= '0' && *p <= '9'))) {
        // $? $# $@ $* $$ $!、位置の引数 $0〜$9（$10 からは ${10}）
        end = p + 1;
    } else if (name_start(*p)) {
        end = p;
        while (name_char(*end))
            end++;
    } else {
        return 0;
    }
    *pp = end;
    if (!put_raw(words, w, wsize, quoted ? M_QVAR : M_VAR, name, end))
        return TOK_ERROR;
    words[*w - 1] = M_END;
    return 1;
}

// 語の終わりか（引用符の外で）
static bool word_end(const char *p)
{
    return !*p || *p == ' ' || *p == '\t' || *p == '\n' || *p == '|' || *p == '>' || *p == '<' || *p == ';' ||
           *p == '&' || *p == '(' || *p == ')';
}

// 引用された文字を書く（ファイル名の展開に使う文字には M_LIT を付ける）
static bool put_quoted(char *words, size_t *w, size_t wsize, char c)
{
    if ((glob_char(c) || c == ']' || c == '\\' || c == '{' || c == '}' || c == ',') && !put(words, w, wsize, M_LIT))
        return false;
    return put(words, w, wsize, c);
}

// ヒアドキュメント（<<WORD）: 本文は、その行の次の行から WORD だけの行まで
typedef struct {
    int tok;            // 本文を入れる語（T_HEREDOC の次の T_WORD）
    char delim[128];
    bool quoted;        // WORD に引用符があった（本文を展開しない）
    bool dash;          // <<-（行の頭のタブを除く）
} Heredoc;

// p（行の頭）から本文を読み、words に詰める。*pp を区切りの行の次に進める。区切りがなければ TOK_INCOMPLETE
static int read_heredoc(const char **pp, Heredoc *h, Token *toks, char *words, size_t *w, size_t wsize)
{
    const char *p = *pp;
    size_t start = *w;
    size_t dl = strlen(h->delim);
    for (;;) {
        if (!*p)
            return TOK_INCOMPLETE;
        const char *le = strchr(p, '\n');
        if (!le)
            le = p + strlen(p);
        const char *q = p;
        if (h->dash)
            while (q < le && *q == '\t')
                q++;
        if ((size_t)(le - q) == dl && !memcmp(q, h->delim, dl)) {
            p = *le ? le + 1 : le;
            break;
        }
        if (!*le)
            return TOK_INCOMPLETE;  // 区切りの行がまだない
        while (q < le) {
            if (!h->quoted && (*q == '$' || *q == '`')) {
                int r = scan_dollar(&q, words, w, wsize, true);
                if (r < 0)
                    return r;
                if (r > 0) {
                    toks[h->tok].has_exp = true;
                    continue;
                }
            }
            if (!h->quoted && *q == '\\' && q + 1 < le && (q[1] == '$' || q[1] == '`' || q[1] == '\\'))
                q++;
            if (!put(words, w, wsize, *q++))
                return TOK_ERROR;
        }
        if (!put(words, w, wsize, '\n'))
            return TOK_ERROR;
        p = le + 1;
    }
    if (!put(words, w, wsize, '\0'))
        return TOK_ERROR;
    toks[h->tok].s = words + start;
    *pp = p;
    return 0;
}

// line を切り分ける（words に引用符を外した語を詰める）。トークンの数、誤りは TOK_ERROR・TOK_INCOMPLETE
static int tokenize_line(const char *line, Token *toks, int max, char *words, size_t wsize)
{
    int n = 0, closed = 0, toff = 0;
    size_t w = 0;
    const char *p = line;
    Heredoc hd[HEREDOC_MAX];
    int nhd = 0;
    for (;;) {
        if (n > closed) {       // 前のトークンの位置
            for (int k = closed; k < n; k++) {
                toks[k].off = toff;
                toks[k].end = (int)(p - line);
            }
            closed = n;
        }
        while (*p == ' ' || *p == '\t' || *p == '\r')
            p++;
        if (!*p)
            break;
        toff = (int)(p - line);
        if (n + 2 >= max) {
            syntax_error("too many words%s", "");
            return TOK_ERROR;
        }
        if (*p == '#') {        // 注釈（語の頭の #）
            while (*p && *p != '\n')
                p++;
            continue;
        }
        if (*p == '\n') {
            if (n == 0 || toks[n - 1].kind != T_NL)
                toks[n++] = (Token){.kind = T_NL};
            p++;
            for (int k = 0; k < nhd; k++) {     // この行のヒアドキュメントの本文
                int r = read_heredoc(&p, &hd[k], toks, words, &w, wsize);
                if (r < 0)
                    return r;
            }
            nhd = 0;
            continue;
        }
        if (p[0] == ';' && p[1] == ';') {
            toks[n++] = (Token){.kind = T_DSEMI};
            p += 2;
            continue;
        }
        if (*p == '(' || *p == ')') {
            toks[n++] = (Token){.kind = *p == '(' ? T_LPAREN : T_RPAREN};
            p++;
            continue;
        }
        if (*p == '&' && p[1] != '&') {
            syntax_error("'&' (running in the background) is not supported%s", "");
            return TOK_ERROR;
        }
        if (p[0] == '<' && p[1] == '<') {
            // <<WORD・<<-WORD・<<'WORD'（引用符があれば本文を展開しない）
            if (nhd == HEREDOC_MAX) {
                syntax_error("too many here-documents%s", "");
                return TOK_ERROR;
            }
            Heredoc *h = &hd[nhd];
            *h = (Heredoc){.dash = p[2] == '-'};
            p += h->dash ? 3 : 2;
            while (*p == ' ' || *p == '\t')
                p++;
            size_t dl = 0;
            while (!word_end(p)) {
                if (*p == '\'' || *p == '"') {
                    char qc = *p++;
                    h->quoted = true;
                    while (*p && *p != qc && dl + 1 < sizeof h->delim)
                        h->delim[dl++] = *p++;
                    if (*p != qc)
                        return TOK_INCOMPLETE;
                    p++;
                } else if (*p == '\\' && p[1]) {
                    h->quoted = true;
                    if (dl + 1 < sizeof h->delim)
                        h->delim[dl++] = p[1];
                    p += 2;
                } else if (dl + 1 < sizeof h->delim) {
                    h->delim[dl++] = *p++;
                } else {
                    p++;
                }
            }
            h->delim[dl] = '\0';
            if (dl == 0) {
                syntax_error("near unexpected token '%s'", "newline");
                return TOK_ERROR;
            }
            toks[n++] = (Token){.kind = T_HEREDOC};
            h->tok = n;
            toks[n++] = (Token){.kind = T_WORD, .s = (char *)""};
            nhd++;
            continue;
        }
        if (p[0] == '&' && p[1] == '&') {
            toks[n++] = (Token){.kind = T_AND};
            p += 2;
            continue;
        }
        if (p[0] == '|' && p[1] == '|') {
            toks[n++] = (Token){.kind = T_OR};
            p += 2;
            continue;
        }
        if (*p == ';') {
            toks[n++] = (Token){.kind = T_SEMI};
            p++;
            continue;
        }
        if (*p == '|') {
            toks[n++] = (Token){.kind = T_PIPE};
            p++;
            continue;
        }
        // [N]< [N]> [N]>> [N]>&M [N]>&- [N]<&M（N は 0〜2。なければ < は 0、> は 1）
        const char *op = *p >= '0' && *p <= '2' && (p[1] == '<' || p[1] == '>') ? p + 1 : p;
        if (*op == '<' || *op == '>') {
            int fd = op > p ? *p - '0' : *op == '>';
            if (op[1] == '&') {
                bool one = op[2] && word_end(op + 3);
                if (!one || !strchr("012-", op[2])) {
                    syntax_error("only &0, &1, &2 and &- can follow '%s'", *op == '>' ? ">" : "<");
                    return TOK_ERROR;
                }
                toks[n++] = (Token){.kind = T_DUP, .fd = fd, .to = op[2] == '-' ? -1 : op[2] - '0'};
                p = op + 3;
            } else {
                bool append = op[0] == '>' && op[1] == '>';
                toks[n++] = (Token){.kind = *op == '<' ? T_IN : append ? T_APPEND : T_OUT, .fd = fd};
                p = op + (append ? 2 : 1);
            }
            continue;
        }
        size_t start = w;
        Token *t = &toks[n++];
        *t = (Token){.kind = T_WORD, .s = words + w, .plain = true};
        while (!word_end(p)) {
            // ~ と ~/...（語の頭か、NAME= の直後）は $HOME（展開した値は分け直さない）
            if (*p == '~' && (p[1] == '/' || word_end(p + 1)) &&
                (w == start || (words[w - 1] == '=' && is_assignment(words + start)))) {
                // 始めと終わりは同じ配列から（"HOME", "HOME" + 4 と書くと、文字列リテラルをまとめない
                // コンパイラ（slimcc）では別の場所になる。2026-11-16 に slimcc 版のカーネルで見つけた）
                static const char home[] = "HOME";
                if (!put_raw(words, &w, wsize, M_QVAR, home, home + 4))
                    return TOK_ERROR;
                words[w - 1] = M_END;
                t->has_exp = true;
                t->plain = false;
                p++;
                continue;
            }
            // "$@" だけは、引数がなければ語ごとなくなる（引用符の印を付けない）
            if (p[0] == '"' && p[1] == '$' && p[2] == '@' && p[3] == '"') {
                static const char at[] = "@";
                if (!put_raw(words, &w, wsize, M_QVAR, at, at + 1))
                    return TOK_ERROR;
                words[w - 1] = M_END;
                t->has_exp = true;
                t->plain = false;
                p += 4;
                continue;
            }
            if (*p == '{' && !word_end(p + 1)) {
                t->brace = true;        // {a,b}・{1..3} かもしれない（展開のときに確かめる）
                t->has_exp = true;
                t->plain = false;
            }
            if (*p == '\'') {
                t->plain = false;
                if (!put(words, &w, wsize, M_QUOTE))
                    return TOK_ERROR;
                for (p++; *p && *p != '\''; p++)
                    if (!put_quoted(words, &w, wsize, *p))
                        return TOK_ERROR;
                if (!*p)
                    return TOK_INCOMPLETE;
                p++;
            } else if (*p == '"') {
                t->plain = false;
                if (!put(words, &w, wsize, M_QUOTE))
                    return TOK_ERROR;
                for (p++; *p && *p != '"';) {
                    if (*p == '$' || *p == '`') {
                        int r = scan_dollar(&p, words, &w, wsize, true);
                        if (r < 0)
                            return r;
                        if (r > 0) {
                            t->has_exp = true;
                            continue;
                        }
                    }
                    if (*p == '\\' && (p[1] == '"' || p[1] == '\\' || p[1] == '$' || p[1] == '`'))
                        p++;
                    if (!put_quoted(words, &w, wsize, *p++))
                        return TOK_ERROR;
                }
                if (!*p)
                    return TOK_INCOMPLETE;
                p++;
            } else if (*p == '\\') {
                t->plain = false;
                if (!p[1] || (p[1] == '\n' && !p[2]))
                    return TOK_INCOMPLETE;      // 行の終わりの \（続きの行へ）
                if (p[1] == '\n') {             // \ と改行は、なかったことにする
                    p += 2;
                    continue;
                }
                if (!put_quoted(words, &w, wsize, p[1]))
                    return TOK_ERROR;
                p += 2;
            } else if (*p == '$' || *p == '`') {
                int r = scan_dollar(&p, words, &w, wsize, false);
                if (r < 0)
                    return r;
                if (r > 0) {
                    t->has_exp = true;
                    t->plain = false;
                } else if (!put(words, &w, wsize, *p++)) {
                    return TOK_ERROR;
                }
            } else {
                if (glob_char(*p)) {
                    t->has_exp = true;  // ファイル名の展開がいるかもしれない
                    t->plain = false;
                }
                if (!put(words, &w, wsize, *p++))
                    return TOK_ERROR;
            }
        }
        if (!put(words, &w, wsize, '\0'))
            return TOK_ERROR;
        t->assign = is_assignment(words + start);
        if (memchr(words + start, M_LIT, w - start))
            t->has_exp = true;  // 引用された * ? [ がある（case のパターンで文字どおりに扱うため、印を残す）
        if (!t->has_exp) {      // 展開しない語は、引用符の印を今のうちに除く
            size_t k = start;
            for (size_t i = start; i < w; i++) {
                if (words[i] == M_QUOTE)
                    continue;
                if (words[i] == M_LIT)
                    i++;
                words[k++] = words[i];
            }
            w = k;
        }
    }
    for (int k = closed; k < n; k++) {
        toks[k].off = toff;
        toks[k].end = (int)(p - line);
    }
    if (nhd > 0)
        return TOK_INCOMPLETE;      // ヒアドキュメントの本文がまだない
    return n;
}

// ---- 構文 ----

enum { N_SIMPLE, N_PIPE, N_AND, N_OR, N_SEQ, N_NOT, N_IF, N_FOR, N_WHILE, N_UNTIL, N_GROUP, N_SUBSHELL, N_CASE,
       N_CASEITEM, N_FUNCDEF, N_TIME };

typedef struct Node {
    int kind;
    int a, b;           // N_SIMPLE: 語とリダイレクトの範囲 [a, b)。N_FOR: 名前の位置 a、語の範囲 [wa, wb)。
                        // N_CASE: 語の位置 a。N_CASEITEM: パターン（| をはさむ）の範囲 [wa, wb)。
                        // N_FUNCDEF: 名前の位置 a、本体のトークンの範囲 [wa, wb)
    int wa, wb;
    int ra, rb;         // if・for・while の後ろのリダイレクトの範囲
    bool for_in;        // for に in がある
    struct Node *l, *r, *x;     // N_PIPE: l = この段、r = 次の N_PIPE。if: l 条件・r then・x elif か else
} Node;

typedef struct {
    Token *t;
    int n, pos;
    Node *nodes;
    int nn, cap_nodes;
    int err;            // 0、TOK_ERROR、TOK_INCOMPLETE
    int paren, in_case; // ( … ) の中・case の中（) と ;; で並びが終わる）
    const char *text;   // 元の文（関数の本体を文字列で覚える）
} Parser;

static Node *new_node(Parser *P, int kind)
{
    if (P->nn == P->cap_nodes) {
        syntax_error("too complex%s", "");
        P->err = TOK_ERROR;
        return nullptr;
    }
    Node *n = &P->nodes[P->nn++];
    *n = (Node){.kind = kind};
    return n;
}

static bool is_word(const Parser *P, const char *w)
{
    return P->pos < P->n && P->t[P->pos].kind == T_WORD && P->t[P->pos].plain && !strcmp(P->t[P->pos].s, w);
}

static bool at_stop(const Parser *P, const char *const *stops)
{
    for (; stops && *stops; stops++)
        if (is_word(P, *stops))
            return true;
    return false;
}

static const char *token_text(const Token *t)
{
    switch (t->kind) {
    case T_WORD: return t->s;
    case T_PIPE: return "|";
    case T_AND: return "&&";
    case T_OR: return "||";
    case T_SEMI: return ";";
    case T_NL: return "newline";
    case T_IN: return "<";
    case T_OUT: return ">";
    case T_APPEND: return ">>";
    case T_LPAREN: return "(";
    case T_RPAREN: return ")";
    case T_DSEMI: return ";;";
    case T_HEREDOC: return "<<";
    default: return ">&";
    }
}

static void unexpected(Parser *P)
{
    if (P->err)
        return;
    if (P->pos >= P->n) {
        P->err = TOK_INCOMPLETE;
        return;
    }
    syntax_error("near unexpected token '%s'", token_text(&P->t[P->pos]));
    P->err = TOK_ERROR;
}

static void skip_nl(Parser *P)
{
    while (P->pos < P->n && P->t[P->pos].kind == T_NL)
        P->pos++;
}

static bool expect(Parser *P, const char *w)
{
    if (is_word(P, w)) {
        P->pos++;
        return true;
    }
    unexpected(P);
    return false;
}

static bool is_redirect(int kind)
{
    return kind == T_OUT || kind == T_APPEND || kind == T_IN || kind == T_DUP || kind == T_HEREDOC;
}

// ) か ;; で並びが終わるところか
static bool at_list_end(const Parser *P)
{
    if (P->pos >= P->n)
        return false;
    int k = P->t[P->pos].kind;
    return (k == T_RPAREN && P->paren) || (k == T_DSEMI && P->in_case);
}

static Node *parse_list(Parser *P, const char *const *stops);

// if・for・while の後ろのリダイレクト
static bool parse_redirects(Parser *P, Node *n)
{
    n->ra = P->pos;
    while (P->pos < P->n && is_redirect(P->t[P->pos].kind)) {
        if (P->t[P->pos].kind != T_DUP) {
            if (P->pos + 1 >= P->n || P->t[P->pos + 1].kind != T_WORD) {
                P->pos++;
                unexpected(P);
                if (P->err == TOK_INCOMPLETE) {      // > の後で行が終わった
                    syntax_error("near unexpected token '%s'", "newline");
                    P->err = TOK_ERROR;
                }
                return false;
            }
            P->pos++;
        }
        P->pos++;
    }
    n->rb = P->pos;
    return true;
}

static Node *parse_if(Parser *P)
{
    static const char *const s_then[] = {"then", nullptr};
    static const char *const s_body[] = {"elif", "else", "fi", nullptr};
    static const char *const s_fi[] = {"fi", nullptr};
    P->pos++;       // if
    Node *top = new_node(P, N_IF);
    if (!top || !(top->l = parse_list(P, s_then)) || !expect(P, "then") || !(top->r = parse_list(P, s_body)))
        return nullptr;
    Node *cur = top;
    while (is_word(P, "elif")) {
        P->pos++;
        Node *e = new_node(P, N_IF);
        if (!e || !(e->l = parse_list(P, s_then)) || !expect(P, "then") || !(e->r = parse_list(P, s_body)))
            return nullptr;
        cur->x = e;
        cur = e;
    }
    if (is_word(P, "else")) {
        P->pos++;
        if (!(cur->x = parse_list(P, s_fi)))
            return nullptr;
    }
    return expect(P, "fi") ? top : nullptr;
}

static Node *parse_loop_body(Parser *P, Node *n)
{
    static const char *const s_done[] = {"done", nullptr};
    if (!expect(P, "do") || !(n->r = parse_list(P, s_done)) || !expect(P, "done"))
        return nullptr;
    return n;
}

static Node *parse_for(Parser *P)
{
    P->pos++;       // for
    Node *n = new_node(P, N_FOR);
    if (!n)
        return nullptr;
    if (P->pos >= P->n || P->t[P->pos].kind != T_WORD || !P->t[P->pos].plain || !name_start(P->t[P->pos].s[0])) {
        unexpected(P);
        return nullptr;
    }
    for (const char *q = P->t[P->pos].s; *q; q++)
        if (!name_char(*q)) {
            unexpected(P);
            return nullptr;
        }
    n->a = P->pos++;
    skip_nl(P);
    if (is_word(P, "in")) {
        P->pos++;
        n->for_in = true;
        n->wa = P->pos;
        while (P->pos < P->n && P->t[P->pos].kind == T_WORD)
            P->pos++;
        n->wb = P->pos;
        if (P->pos >= P->n || (P->t[P->pos].kind != T_SEMI && P->t[P->pos].kind != T_NL)) {
            unexpected(P);
            return nullptr;
        }
        P->pos++;
    } else if (P->pos < P->n && P->t[P->pos].kind == T_SEMI) {
        P->pos++;
    }
    skip_nl(P);
    return parse_loop_body(P, n);
}

static Node *parse_while(Parser *P, int kind)
{
    static const char *const s_do[] = {"do", nullptr};
    P->pos++;       // while・until
    Node *n = new_node(P, kind);
    if (!n || !(n->l = parse_list(P, s_do)))
        return nullptr;
    return parse_loop_body(P, n);
}

static Node *parse_command(Parser *P);

// ( … ): 中を、変数・cd などを持ち越さずに動かす
static Node *parse_subshell(Parser *P)
{
    P->pos++;
    Node *n = new_node(P, N_SUBSHELL);
    if (!n)
        return nullptr;
    int saved_case = P->in_case;
    P->in_case = 0;
    P->paren++;
    n->l = parse_list(P, nullptr);
    P->paren--;
    P->in_case = saved_case;
    if (P->err)
        return nullptr;
    if (P->pos >= P->n) {
        P->err = TOK_INCOMPLETE;
        return nullptr;
    }
    if (P->t[P->pos].kind != T_RPAREN || !n->l) {
        unexpected(P);
        return nullptr;
    }
    P->pos++;
    return n;
}

// { …; }
static Node *parse_group(Parser *P)
{
    static const char *const s_close[] = {"}", nullptr};
    P->pos++;
    Node *n = new_node(P, N_GROUP);
    if (!n || !(n->l = parse_list(P, s_close)) || !expect(P, "}"))
        return nullptr;
    return n;
}

// case 語 in パターン[|パターン]) 並び ;; … esac
static Node *parse_case(Parser *P)
{
    static const char *const s_esac[] = {"esac", nullptr};
    P->pos++;
    Node *n = new_node(P, N_CASE);
    if (!n)
        return nullptr;
    if (P->pos >= P->n || P->t[P->pos].kind != T_WORD) {
        unexpected(P);
        return nullptr;
    }
    n->a = P->pos++;
    skip_nl(P);
    if (!expect(P, "in"))
        return nullptr;
    Node **tail = &n->x;
    for (;;) {
        skip_nl(P);
        if (is_word(P, "esac")) {
            P->pos++;
            return n;
        }
        if (P->pos < P->n && P->t[P->pos].kind == T_LPAREN)
            P->pos++;
        Node *it = new_node(P, N_CASEITEM);
        if (!it)
            return nullptr;
        it->wa = P->pos;
        for (;;) {
            if (P->pos >= P->n || P->t[P->pos].kind != T_WORD) {
                unexpected(P);
                return nullptr;
            }
            P->pos++;
            if (P->pos < P->n && P->t[P->pos].kind == T_PIPE) {
                P->pos++;
                continue;
            }
            break;
        }
        it->wb = P->pos;
        if (P->pos >= P->n || P->t[P->pos].kind != T_RPAREN) {
            unexpected(P);
            return nullptr;
        }
        P->pos++;
        skip_nl(P);
        if (!(P->pos < P->n && P->t[P->pos].kind == T_DSEMI) && !is_word(P, "esac")) {
            P->in_case++;
            it->l = parse_list(P, s_esac);
            P->in_case--;
            if (!it->l)
                return nullptr;
        }
        *tail = it;
        tail = &it->x;
        if (P->pos < P->n && P->t[P->pos].kind == T_DSEMI) {
            P->pos++;
            continue;
        }
        if (is_word(P, "esac"))
            continue;
        unexpected(P);
        return nullptr;
    }
}

// NAME() 本体・function NAME [()] 本体（本体は { …; } などの複合のコマンド）
static Node *parse_funcdef(Parser *P, bool keyword)
{
    if (keyword)
        P->pos++;
    Node *n = new_node(P, N_FUNCDEF);
    if (!n)
        return nullptr;
    if (P->pos >= P->n || P->t[P->pos].kind != T_WORD || !P->t[P->pos].plain) {
        unexpected(P);
        return nullptr;
    }
    n->a = P->pos++;
    if (P->pos + 1 < P->n && P->t[P->pos].kind == T_LPAREN && P->t[P->pos + 1].kind == T_RPAREN)
        P->pos += 2;
    else if (!keyword) {
        unexpected(P);
        return nullptr;
    }
    skip_nl(P);
    if (P->pos >= P->n) {
        P->err = TOK_INCOMPLETE;
        return nullptr;
    }
    n->wa = P->pos;
    Node *body = parse_command(P);
    if (!body)
        return nullptr;
    if (body->kind == N_SIMPLE) {
        P->pos = n->wa;
        unexpected(P);
        return nullptr;
    }
    n->wb = P->pos;
    n->l = body;
    return n;
}

static Node *parse_command(Parser *P)
{
    static const char *const closers[] = {"then", "elif", "else", "fi", "do", "done", "}", "esac", nullptr};
    if (P->pos >= P->n) {
        unexpected(P);
        return nullptr;
    }
    Node *n = nullptr;
    if (is_word(P, "if"))
        n = parse_if(P);
    else if (is_word(P, "for"))
        n = parse_for(P);
    else if (is_word(P, "while"))
        n = parse_while(P, N_WHILE);
    else if (is_word(P, "until"))
        n = parse_while(P, N_UNTIL);
    else if (is_word(P, "case"))
        n = parse_case(P);
    else if (is_word(P, "{"))
        n = parse_group(P);
    else if (P->t[P->pos].kind == T_LPAREN)
        n = parse_subshell(P);
    else if (is_word(P, "function"))
        return parse_funcdef(P, true);
    else if (P->t[P->pos].kind == T_WORD && P->t[P->pos].plain && P->pos + 1 < P->n &&
             P->t[P->pos + 1].kind == T_LPAREN)
        return parse_funcdef(P, false);
    else if (at_stop(P, closers)) {
        unexpected(P);
        return nullptr;
    } else {
        n = new_node(P, N_SIMPLE);
        if (!n)
            return nullptr;
        n->a = P->pos;
        while (P->pos < P->n) {
            int k = P->t[P->pos].kind;
            if (k == T_PIPE || k == T_AND || k == T_OR || k == T_SEMI || k == T_NL || k == T_RPAREN || k == T_DSEMI)
                break;
            if (k == T_LPAREN) {
                unexpected(P);
                return nullptr;
            }
            if (is_redirect(k) && k != T_DUP) {
                if (P->pos + 1 >= P->n || P->t[P->pos + 1].kind != T_WORD) {
                    P->pos++;
                    if (P->pos >= P->n)
                        syntax_error("near unexpected token '%s'", "newline");
                    else
                        syntax_error("near unexpected token '%s'", token_text(&P->t[P->pos]));
                    P->err = TOK_ERROR;
                    return nullptr;
                }
                P->pos++;
            }
            P->pos++;
        }
        n->b = P->pos;
        if (n->a == n->b) {
            unexpected(P);
            return nullptr;
        }
        return n;
    }
    if (!n || !parse_redirects(P, n))
        return nullptr;
    return n;
}

// time の測り方: real は経った時間。user は、アプリが使えるコア（コア 0〜2。サービスのコアは除く）が眠っていなかった
// 時間の合計（Linux でスレッドの CPU 時間を足すのと同じ考え。シェルの分も入る）。sys は 0（Monocs はアプリと OS を
// 分けて数えない。どちらも EL1）
typedef struct {
    uint64_t us;
    uint64_t user;      // getrusage の ru_utime（Monocs: シェルを始めてからの、アプリのコアの眠っていなかった時間）
} TimeMark;

static void time_mark(TimeMark *t)
{
    t->us = now_us();
    struct rusage ru;
    getrusage(RUSAGE_SELF, &ru);
    t->user = (uint64_t)ru.ru_utime.tv_sec * 1000000 + (uint64_t)ru.ru_utime.tv_usec;
}

static void time_report(const TimeMark *a, const TimeMark *b, bool posix_fmt)
{
    uint64_t real = b->us - a->us, user = b->user - a->user;
    fflush(stdout);
    if (posix_fmt) {
        fprintf(stderr, "real %llu.%02llu\nuser %llu.%02llu\nsys 0.00\n", (unsigned long long)(real / 1000000),
                (unsigned long long)(real % 1000000 / 10000), (unsigned long long)(user / 1000000),
                (unsigned long long)(user % 1000000 / 10000));
        return;
    }
    // bash の形（前に空の行、分と秒、ミリ秒まで）
    fprintf(stderr, "\nreal\t%llum%llu.%03llus\nuser\t%llum%llu.%03llus\nsys\t0m0.000s\n",
            (unsigned long long)(real / 60000000), (unsigned long long)(real / 1000000 % 60),
            (unsigned long long)(real % 1000000 / 1000), (unsigned long long)(user / 60000000),
            (unsigned long long)(user / 1000000 % 60), (unsigned long long)(user % 1000000 / 1000));
}

static Node *parse_pipeline(Parser *P)
{
    // time [-p]（bash と同じく、パイプライン全体に掛かる予約語。2026-11-16）
    bool timed = false, posix_fmt = false;
    if (is_word(P, "time")) {
        timed = true;
        P->pos++;
        if (is_word(P, "-p")) {
            posix_fmt = true;
            P->pos++;
        }
    }
    bool negate = false;
    if (is_word(P, "!")) {
        negate = true;
        P->pos++;
    }
    Node *c = parse_command(P);
    if (!c)
        return nullptr;
    if (P->pos < P->n && P->t[P->pos].kind == T_PIPE) {
        Node *head = new_node(P, N_PIPE), *tail = head;
        if (!head)
            return nullptr;
        head->l = c;
        while (P->pos < P->n && P->t[P->pos].kind == T_PIPE) {
            P->pos++;
            skip_nl(P);
            Node *d = parse_command(P);
            Node *p = d ? new_node(P, N_PIPE) : nullptr;
            if (!p)
                return nullptr;
            p->l = d;
            tail->r = p;
            tail = p;
        }
        c = head;
    }
    if (negate) {
        Node *n = new_node(P, N_NOT);
        if (!n)
            return nullptr;
        n->l = c;
        c = n;
    }
    if (timed) {
        Node *n = new_node(P, N_TIME);
        if (!n)
            return nullptr;
        n->l = c;
        n->a = posix_fmt;
        c = n;
    }
    return c;
}

static Node *parse_and_or(Parser *P)
{
    Node *l = parse_pipeline(P);
    while (l && P->pos < P->n && (P->t[P->pos].kind == T_AND || P->t[P->pos].kind == T_OR)) {
        int kind = P->t[P->pos].kind == T_AND ? N_AND : N_OR;
        P->pos++;
        skip_nl(P);
        Node *r = parse_pipeline(P);
        Node *n = r ? new_node(P, kind) : nullptr;
        if (!n)
            return nullptr;
        n->l = l;
        n->r = r;
        l = n;
    }
    return l;
}

// コマンドの並び（; か改行で区切る）。stops の語（then・fi など）か終わりまで。stops があるのに終わったら続きがいる
static Node *parse_list(Parser *P, const char *const *stops)
{
    Node *seq = nullptr;
    for (;;) {
        skip_nl(P);
        if (P->pos >= P->n) {
            if (stops || P->paren)
                P->err = TOK_INCOMPLETE;
            break;
        }
        if (at_stop(P, stops) || at_list_end(P))
            break;
        Node *c = parse_and_or(P);
        if (!c)
            return nullptr;
        if (seq) {
            Node *n = new_node(P, N_SEQ);
            if (!n)
                return nullptr;
            n->l = seq;
            n->r = c;
            seq = n;
        } else {
            seq = c;
        }
        if (P->pos >= P->n)
            continue;
        int k = P->t[P->pos].kind;
        if (k == T_SEMI || k == T_NL) {
            P->pos++;
            continue;
        }
        if (at_stop(P, stops) || at_list_end(P))
            break;
        unexpected(P);
        return nullptr;
    }
    if (P->err)
        return nullptr;
    if (!seq && stops) {
        unexpected(P);
        return nullptr;
    }
    return seq;
}

// ---- 展開 ----

// 伸びる文字の並び
typedef struct {
    char *p;
    size_t len, cap;
} SBuf;

static bool sb_add(SBuf *b, const char *s, size_t n)
{
    if (b->len + n + 1 > b->cap) {
        size_t cap = b->cap ? b->cap * 2 : 256;
        while (cap < b->len + n + 1)
            cap *= 2;
        char *p = realloc(b->p, cap);
        if (!p)
            return false;
        b->p = p;
        b->cap = cap;
    }
    memcpy(b->p + b->len, s, n);
    b->len += n;
    b->p[b->len] = '\0';
    return true;
}

static bool sb_adds(SBuf *b, const char *s)
{
    return sb_add(b, s, strlen(s));
}

static bool exp_failed;     // 展開の誤り（${X:?}、計算の誤り）。コマンドは動かさず、終了の値 1

// 変数の値（$? は last_status、ほかは環境変数かシェルの変数）。ない変数は NULL
static const char *var_lookup(const char *name, size_t n, char *tmp, size_t tsize)
{
    if (n == 1 && name[0] == '?') {
        snprintf(tmp, tsize, "%d", last_status);
        return tmp;
    }
    if (n == 1 && name[0] == '#') {
        snprintf(tmp, tsize, "%d", pos_argc);
        return tmp;
    }
    if (n == 1 && name[0] == '$')
        return "1";     // シェルの番号（プロセスはないので、いつも 1）
    if (n == 1 && name[0] == '!')
        return nullptr; // 裏で動かしたものはない
    if (n == 1 && name[0] == '0')
        return "sh";
    if (n == 1 && (name[0] == '@' || name[0] == '*')) {
        // 引数を空白でつなぐ（"$@" は expand_tokens が 1 つずつの語にする）
        static char *joined;
        free(joined);
        size_t len = 1;
        for (int i = 0; i < pos_argc; i++)
            len += strlen(pos_argv[i]) + 1;
        joined = malloc(len);
        if (!joined)
            return "";
        joined[0] = '\0';
        for (int i = 0; i < pos_argc; i++) {
            if (i)
                strcat(joined, " ");
            strcat(joined, pos_argv[i]);
        }
        return joined;
    }
    if (name[0] >= '1' && name[0] <= '9') {
        int k = 0;
        for (size_t i = 0; i < n; i++) {
            if (name[i] < '0' || name[i] > '9')
                return nullptr;
            k = k * 10 + (name[i] - '0');
        }
        return k <= pos_argc ? pos_argv[k - 1] : nullptr;
    }
    if (n >= tsize)
        return nullptr;
    memcpy(tmp, name, n);
    tmp[n] = '\0';
    const char *v = getenv(tmp);
    return v ? v : svar_get(tmp);
}

static const char *var_value(const char *name, size_t n, char *tmp, size_t tsize)
{
    const char *v = var_lookup(name, n, tmp, tsize);
    return v ? v : "";
}

// NAME に値を入れる（export してあれば環境変数、なければシェルの変数）
static void set_var(const char *name, const char *value)
{
    if (getenv(name))
        setenv(name, value, 1);
    else
        svar_set(name, value);
}


// ---- 0〜2 の付け替え（2026-12-15。カーネルの中のシェルのときは、カーネルの向け先の仕組みだった）----
// Linux のシェルと同じく dup2 で。段（redir_push）ごとに今の 0〜2 を dup で控え、redir_end でその段の始めに戻し、
// redir_pop で前の段に戻す。動かすプログラムは付け替えを受け継ぐ（カーネルが、終わったら戻す）
#define REDIR_MAX 64
static short redir_saved[REDIR_MAX][3];
static int redir_n;

static void redir_flush(void)
{
    fflush(stdout);
    fflush(stderr);
}

static bool redir_push(void)
{
    if (redir_n == REDIR_MAX) {
        errno = EMFILE;
        return false;
    }
    redir_flush();
    monocs_fd_hold(redir_saved[redir_n]);   // 番号を使わずに控える（動かすプログラムの open の番号をずらさない）
    redir_n++;
    return true;
}

// 今の段の始めに戻す（そのコマンドだけの向け先を外す）
static void redir_end(void)
{
    if (redir_n == 0)
        return;
    redir_flush();
    monocs_fd_put(redir_saved[redir_n - 1]);
    monocs_fd_hold(redir_saved[redir_n - 1]);
    clearerr(stdin);    // 前のコマンドが stdin を終わりまで読んだ印を消す
}

static void redir_pop(void)
{
    if (redir_n == 0)
        return;
    redir_n--;
    redir_flush();
    monocs_fd_put(redir_saved[redir_n]);
    clearerr(stdin);
}

static bool redir_file(int fd, const char *path, int flags)
{
    redir_flush();
    // 番号をふさがずに開く（open・dup2・close だと、その番号が動かすプログラムの open に使われない）
    if (monocs_fd_open(fd, path, flags) < 0)
        return false;
    if (fd == 0)
        clearerr(stdin);
    return true;
}

static bool redir_in(const char *path)
{
    return redir_file(0, path, O_RDONLY);
}

static bool redir_out(const char *path)
{
    return redir_file(1, path, O_WRONLY | O_CREAT | O_TRUNC);
}

// 番号 fd を、番号 to と同じ向け先にする（>&N）。to が -1 なら閉じる（>&-）
static bool redir_dup(int fd, int to)
{
    redir_flush();
    if (to < 0)
        close(fd);
    else if (dup2(to, fd) != fd)
        return false;
    if (fd == 0)
        clearerr(stdin);
    return true;
}

// 一時ファイルの名前（パイプ・ヒアドキュメント・$(...)）。シェルが入れ子で動く（system() の sh -c など）ので、
// getpid（Monocs ではプログラムを動かすたびに変わる）でも分ける
// 置き場所はメモリの中の /dev/tmp（2026-12-29。前は SD カードの /tmp で、ほかのファイルの書き出しを待つことがあった）。
// それのない古いカーネルでは /tmp
static void tmp_name(char *buf, size_t size, const char *kind)
{
    static unsigned seq;    // 毎回違う番号。前は段の番号で、{ a; b | c; } | d の内と外が同じファイルになり、c が自分の出力を読み続けた
    static const char *dir;
    if (!dir) {
        int fd = open("/dev/tmp/.sh", O_WRONLY | O_CREAT, 0600);
        dir = fd >= 0 ? "/dev/tmp" : "/tmp";
        if (fd >= 0) {
            close(fd);
            unlink("/dev/tmp/.sh");
        }
    }
    snprintf(buf, size, "%s/.%s%d-%u", dir, kind, (int)getpid(), ++seq);
}

static int run_text(const char *text);
static int run_here(const char *text);

// $(...): cmd を入れ子で動かし、標準出力を一時ファイル（.subN）に取って返す（malloc。終わりの改行は除く）。
// 中の cd・export・代入は外に残さない（bash のサブシェルと同じ）
static int subst_status = -1;   // このコマンドで最後に動かした $(...) の終了の値（なければ -1。代入だけの行の $?）

static char *capture(const char *cmd)
{
    char path[48];
    tmp_name(path, sizeof path, "sub");
    char cwd[512];
    bool have_cwd = getcwd(cwd, sizeof cwd) != nullptr;
    ShellSaved saved;
    shell_save(&saved, true, true);
    int outer_subst = subst_status;
    int st = 1;
    if (redir_push()) {
        if (redir_out(path) && redir_push()) {
            nest++;
            st = take_exit(run_text(cmd));
            nest--;
            redir_pop();
        }
        redir_pop();
    }
    shell_restore(&saved);
    if (have_cwd)
        chdir(cwd);
    subst_status = outer_subst;
    SBuf out = {0};
    FILE *f = fopen(path, "r");
    if (f) {
        char buf[1024];
        size_t k;
        while ((k = fread(buf, 1, sizeof buf, f)) > 0)
            if (!sb_add(&out, buf, k))
                break;
        fclose(f);
    }
    unlink(path);
    if (!out.p && !sb_add(&out, "", 0))
        return nullptr;
    while (out.len > 0 && out.p[out.len - 1] == '\n')
        out.p[--out.len] = '\0';
    last_status = subst_status = st & 0xFF;
    return out.p;
}

static bool expand_raw(const char *s, size_t n, SBuf *out);

// ---- $((式)) ----
// 整数（long long）。演算子: ( ) 単項の + - ! ~、* / %、+ -、<< >>、< <= > >=、== !=、&、^、|、&&、||、? :。
// 名前は変数の値（空・ないものは 0）。数は 10 進・0x の 16 進・0 で始まる 8 進

typedef struct {
    const char *p;
    bool err;
} Arith;

static long long ar_cond(Arith *a);

static void ar_ws(Arith *a)
{
    while (*a->p == ' ' || *a->p == '\t' || *a->p == '\n')
        a->p++;
}

static bool ar_op(Arith *a, const char *op)
{
    ar_ws(a);
    size_t n = strlen(op);
    if (strncmp(a->p, op, n) != 0)
        return false;
    // 1 文字の演算子は、2 文字の演算子の頭なら合わない（< と <<、& と && など）
    if (n == 1 && a->p[1] && strchr("<>&|=", a->p[1]) && strchr("<>&|!=", op[0]) &&
        !(op[0] == '<' && a->p[1] == '=') && !(op[0] == '>' && a->p[1] == '='))
        if (a->p[1] == op[0] || a->p[1] == '=')
            return false;
    a->p += n;
    return true;
}

static long long ar_number(Arith *a, const char *s)
{
    while (*s == ' ' || *s == '\t')
        s++;
    if (!*s)
        return 0;
    char *end;
    long long v = strtoll(s, &end, 0);
    while (*end == ' ' || *end == '\t')
        end++;
    if (*end)
        a->err = true;
    return v;
}

static long long ar_primary(Arith *a)
{
    ar_ws(a);
    if (ar_op(a, "(")) {
        long long v = ar_cond(a);
        if (!ar_op(a, ")"))
            a->err = true;
        return v;
    }
    if (ar_op(a, "+"))
        return ar_primary(a);
    if (ar_op(a, "-"))
        return -ar_primary(a);
    if (ar_op(a, "!"))
        return !ar_primary(a);
    if (ar_op(a, "~"))
        return ~ar_primary(a);
    if (*a->p >= '0' && *a->p <= '9') {
        char *end;
        long long v = strtoll(a->p, &end, 0);
        a->p = end;
        return v;
    }
    if (name_start(*a->p)) {
        const char *s = a->p;
        while (name_char(*a->p))
            a->p++;
        char tmp[128];
        const char *v = var_lookup(s, (size_t)(a->p - s), tmp, sizeof tmp);
        return v ? ar_number(a, v) : 0;
    }
    a->err = true;
    return 0;
}

static long long ar_mul(Arith *a)
{
    long long v = ar_primary(a);
    for (;;) {
        if (ar_op(a, "*"))
            v *= ar_primary(a);
        else if (ar_op(a, "/") || ar_op(a, "%")) {
            bool div = a->p[-1] == '/';
            long long d = ar_primary(a);
            if (d == 0) {
                a->err = true;
                return 0;
            }
            v = div ? v / d : v % d;
        } else
            return v;
    }
}

static long long ar_add(Arith *a)
{
    long long v = ar_mul(a);
    for (;;) {
        if (ar_op(a, "+"))
            v += ar_mul(a);
        else if (ar_op(a, "-"))
            v -= ar_mul(a);
        else
            return v;
    }
}

static long long ar_shift(Arith *a)
{
    long long v = ar_add(a);
    for (;;) {
        if (ar_op(a, "<<"))
            v = (long long)((unsigned long long)v << (ar_add(a) & 63));
        else if (ar_op(a, ">>"))
            v >>= ar_add(a) & 63;
        else
            return v;
    }
}

static long long ar_rel(Arith *a)
{
    long long v = ar_shift(a);
    for (;;) {
        if (ar_op(a, "<="))
            v = v <= ar_shift(a);
        else if (ar_op(a, ">="))
            v = v >= ar_shift(a);
        else if (ar_op(a, "<"))
            v = v < ar_shift(a);
        else if (ar_op(a, ">"))
            v = v > ar_shift(a);
        else
            return v;
    }
}

static long long ar_eq(Arith *a)
{
    long long v = ar_rel(a);
    for (;;) {
        if (ar_op(a, "=="))
            v = v == ar_rel(a);
        else if (ar_op(a, "!="))
            v = v != ar_rel(a);
        else
            return v;
    }
}

static long long ar_band(Arith *a)
{
    long long v = ar_eq(a);
    while (ar_op(a, "&"))
        v &= ar_eq(a);
    return v;
}

static long long ar_bxor(Arith *a)
{
    long long v = ar_band(a);
    while (ar_op(a, "^"))
        v ^= ar_band(a);
    return v;
}

static long long ar_bor(Arith *a)
{
    long long v = ar_bxor(a);
    while (ar_op(a, "|"))
        v |= ar_bxor(a);
    return v;
}

static long long ar_land(Arith *a)
{
    long long v = ar_bor(a);
    while (ar_op(a, "&&")) {
        long long r = ar_bor(a);
        v = v && r;
    }
    return v;
}

static long long ar_lor(Arith *a)
{
    long long v = ar_land(a);
    while (ar_op(a, "||")) {
        long long r = ar_land(a);
        v = v || r;
    }
    return v;
}

static long long ar_cond(Arith *a)
{
    long long c = ar_lor(a);
    if (!ar_op(a, "?"))
        return c;
    long long x = ar_cond(a);
    if (!ar_op(a, ":")) {
        a->err = true;
        return 0;
    }
    long long y = ar_cond(a);
    return c ? x : y;
}

// $((式)) の値を out に。式の中の $NAME・$(...) は先に展開する
static bool arith_value(const char *raw, size_t n, SBuf *out)
{
    SBuf e = {0};
    if (!expand_raw(raw, n, &e) || !e.p)
        sb_add(&e, "", 0);
    Arith a = {e.p ? e.p : "", false};
    long long v = ar_cond(&a);
    ar_ws(&a);
    if (a.err || *a.p) {
        fprintf(stderr, "%s: arithmetic syntax error (or division by 0)\n", e.p ? e.p : "");
        free(e.p);
        exp_failed = true;
        return false;
    }
    free(e.p);
    char buf[32];
    snprintf(buf, sizeof buf, "%lld", v);
    return sb_adds(out, buf);
}

// ---- ${...} ----

// 頭（prefix）か後ろ（!prefix）から、パターンに合ういちばん短い（longest でなければ）・長いところを除く
static void trim_pattern(SBuf *out, const char *v, const char *pat, bool prefix, bool longest)
{
    size_t n = strlen(v);
    char *s = strdup(v);
    if (!s)
        return;
    if (prefix) {
        for (size_t k = 0; k <= n; k++) {
            size_t len = longest ? n - k : k;
            char save = s[len];
            s[len] = '\0';
            bool m = fnmatch(pat, s, 0) == 0;
            s[len] = save;
            if (m) {
                sb_adds(out, v + len);
                free(s);
                return;
            }
        }
    } else {
        for (size_t k = 0; k <= n; k++) {
            size_t pos = longest ? k : n - k;
            if (fnmatch(pat, v + pos, 0) == 0) {
                sb_add(out, v, pos);
                free(s);
                return;
            }
        }
    }
    sb_adds(out, v);
    free(s);
}

static bool expand_raw(const char *s, size_t n, SBuf *out);

// 文字（UTF-8）の数と、k 文字目のバイトの位置
static size_t utf8_count(const char *s)
{
    size_t n = 0;
    for (const unsigned char *q = (const unsigned char *)s; *q; q++)
        n += (*q & 0xC0) != 0x80;
    return n;
}

static size_t utf8_offset(const char *s, size_t k)
{
    size_t i = 0;
    for (; s[i] && k > 0; k--) {
        i++;
        while (((unsigned char)s[i] & 0xC0) == 0x80)
            i++;
    }
    return i;
}

// 式の値（$((…)) と同じ計算）。誤りなら false
static bool arith_eval(const char *raw, size_t n, long long *v)
{
    SBuf e = {0};
    if (!expand_raw(raw, n, &e))
        return false;
    Arith a = {e.p ? e.p : "", false};
    *v = ar_cond(&a);
    ar_ws(&a);
    bool ok = !a.err && !*a.p;
    if (!ok) {
        fprintf(stderr, "%s: arithmetic syntax error\n", e.p ? e.p : "");
        exp_failed = true;
    }
    free(e.p);
    return ok;
}

// ${NAME:位置[:長さ]}（文字の数で。位置・長さが負なら後ろから）
static bool substring_value(SBuf *out, const char *v, const char *spec)
{
    const char *colon = strchr(spec, ':');
    long long off, len = -1;
    if (!arith_eval(spec, colon ? (size_t)(colon - spec) : strlen(spec), &off))
        return false;
    bool has_len = colon != nullptr;
    if (has_len && !arith_eval(colon + 1, strlen(colon + 1), &len))
        return false;
    long long count = (long long)utf8_count(v);
    if (off < 0)
        off += count;
    if (off < 0 || off > count)
        return true;    // 空
    long long end = count;
    if (has_len)
        end = len < 0 ? count + len : off + len;
    if (end > count)
        end = count;
    if (end <= off)
        return true;
    size_t a = utf8_offset(v, (size_t)off), b = utf8_offset(v, (size_t)end);
    return sb_add(out, v + a, b - a);
}

// ${NAME/パターン/置き換え}: いちばん長く合うところを置き換える
static bool replace_value(SBuf *out, const char *v, const char *spec)
{
    bool all = false, head = false, tail = false;
    if (*spec == '/')
        all = true, spec++;
    else if (*spec == '#')
        head = true, spec++;
    else if (*spec == '%')
        tail = true, spec++;
    // パターンと置き換えを分ける（\/ は / として）
    const char *sl = spec;
    while (*sl && *sl != '/') {
        if (*sl == '\\' && sl[1])
            sl++;
        sl++;
    }
    SBuf pat = {0}, rep = {0};
    bool ok = expand_raw(spec, (size_t)(sl - spec), &pat);
    if (ok && *sl)
        ok = expand_raw(sl + 1, strlen(sl + 1), &rep);
    if (!ok || !pat.p || !*pat.p) {
        free(pat.p);
        free(rep.p);
        return ok && sb_adds(out, v);
    }
    const char *r = rep.p ? rep.p : "";
    size_t n = strlen(v);
    char *buf = malloc(n + 1);
    if (!buf) {
        free(pat.p);
        free(rep.p);
        return false;
    }
    size_t i = 0;
    bool done = false;
    while (i <= n && ok) {
        size_t best = (size_t)-1;
        if (!done && (!head || i == 0)) {
            // i から始まる、いちばん長く合うところ（tail なら、終わりまでだけ）
            for (size_t j = n;; j--) {
                if (tail && j != n)
                    break;
                memcpy(buf, v + i, j - i);
                buf[j - i] = '\0';
                if (j > i && fnmatch(pat.p, buf, 0) == 0) {
                    best = j;
                    break;
                }
                if (j == i)
                    break;
            }
        }
        if (best != (size_t)-1) {
            ok = sb_adds(out, r);
            i = best;
            if (!all)
                done = true;
            continue;
        }
        if (i == n)
            break;
        ok = sb_add(out, v + i, 1);
        i++;
    }
    free(buf);
    free(pat.p);
    free(rep.p);
    return ok;
}

// ${中身}（${NAME} 以外の形）の値を out に
static bool param_value(const char *raw, size_t n, SBuf *out)
{
    char *s = strndup(raw, n);
    if (!s)
        return false;
    char tmp[128];
    bool ok = true;
    if (s[0] == '#' && s[1]) {          // ${#NAME}: 長さ（文字の数。UTF-8 の続きのバイトは数えない）
        const char *v = var_value(s + 1, strlen(s + 1), tmp, sizeof tmp);
        size_t len = 0;
        for (const unsigned char *q = (const unsigned char *)v; *q; q++)
            len += (*q & 0xC0) != 0x80;
        char buf[24];
        snprintf(buf, sizeof buf, "%zu", len);
        ok = sb_adds(out, buf);
        free(s);
        return ok;
    }
    const char *q = s;
    if (*q == '?' || (*q >= '1' && *q <= '9'))
        q++;
    else
        while (name_char(*q))
            q++;
    size_t nlen = (size_t)(q - s);
    if (nlen == 0) {
        fprintf(stderr, "${%s}: bad substitution\n", s);
        exp_failed = true;
        free(s);
        return false;
    }
    char name[128];
    snprintf(name, sizeof name, "%.*s", (int)nlen, s);
    const char *v = var_lookup(s, nlen, tmp, sizeof tmp);
    if (*q == '/') {        // ${NAME/パターン/置き換え}・${NAME//…}（すべて）・${NAME/#…}（頭）・${NAME/%…}（後ろ）
        ok = replace_value(out, v ? v : "", q + 1);
        free(s);
        return ok;
    }
    if (*q == ':' && q[1] && !strchr("-=+?", q[1])) {     // ${NAME:位置[:長さ]}
        ok = substring_value(out, v ? v : "", q + 1);
        free(s);
        return ok;
    }
    bool colon = *q == ':';
    if (colon)
        q++;
    char op = *q;
    bool dbl = (op == '#' || op == '%') && q[1] == op;
    const char *word = q + (op ? 1 : 0) + (dbl ? 1 : 0);
    bool unset = !v || (colon && !*v);   // : があれば、空も「ない」とみなす
    SBuf w = {0};
    switch (op) {
    case '-':
    case '=':
    case '+':
    case '?':
        if (op == '+') {
            if (!unset)
                ok = expand_raw(word, strlen(word), out);
            break;
        }
        if (!unset) {
            ok = sb_adds(out, v);
            break;
        }
        ok = expand_raw(word, strlen(word), &w);
        if (!ok)
            break;
        if (op == '-') {
            ok = sb_adds(out, w.p ? w.p : "");
        } else if (op == '=') {
            set_var(name, w.p ? w.p : "");
            ok = sb_adds(out, w.p ? w.p : "");
        } else {
            fprintf(stderr, "%s: %s\n", name, w.p && *w.p ? w.p : "parameter null or not set");
            exp_failed = true;
            ok = false;
        }
        break;
    case '#':
    case '%':
        if (colon) {
            fprintf(stderr, "${%s}: bad substitution\n", s);
            exp_failed = true;
            ok = false;
            break;
        }
        ok = expand_raw(word, strlen(word), &w);
        if (ok)
            trim_pattern(out, v ? v : "", w.p ? w.p : "", op == '#', dbl);
        break;
    default:
        fprintf(stderr, "${%s}: bad substitution\n", s);
        exp_failed = true;
        ok = false;
        break;
    }
    free(w.p);
    free(s);
    return ok;
}

// ${...} の中の語など、引用符のある生の文字を展開して out に（分け直さない。ファイル名の展開もしない）
static bool expand_raw(const char *s, size_t n, SBuf *out)
{
    const char *end = s + n;
    bool dq = false;
    char tmp[128];
    while (s < end) {
        if (!dq && *s == '\'') {
            const char *q = memchr(s + 1, '\'', (size_t)(end - s - 1));
            if (!q)
                q = end;
            if (!sb_add(out, s + 1, (size_t)(q - s - 1)))
                return false;
            s = q < end ? q + 1 : end;
            continue;
        }
        if (*s == '"') {
            dq = !dq;
            s++;
            continue;
        }
        if (*s == '\\' && s + 1 < end) {
            if (!dq || strchr("\"\\$`", s[1]))
                s++;
            if (!sb_add(out, s, 1))
                return false;
            s++;
            continue;
        }
        if (*s == '`') {
            const char *q = memchr(s + 1, '`', (size_t)(end - s - 1));
            if (!q)
                q = end;
            char *cmd = strndup(s + 1, (size_t)(q - s - 1));
            char *v = cmd ? capture(cmd) : nullptr;
            bool ok = v && sb_adds(out, v);
            free(v);
            free(cmd);
            if (!ok)
                return false;
            s = q < end ? q + 1 : end;
            continue;
        }
        if (*s == '$' && s + 1 < end) {
            const char *p = s + 1;
            bool ok = true;
            if (p[0] == '(' && p + 1 < end && p[1] == '(') {
                const char *e = arith_end(p + 2);
                if (!e || e >= end)
                    return false;
                ok = arith_value(p + 2, (size_t)(e - p - 2), out);
                s = e + 2;
            } else if (*p == '(') {
                const char *e = paren_end(p + 1);
                if (!e || e >= end)
                    return false;
                char *cmd = strndup(p + 1, (size_t)(e - p - 1));
                char *v = cmd ? capture(cmd) : nullptr;
                ok = v && sb_adds(out, v);
                free(v);
                free(cmd);
                s = e + 1;
            } else if (*p == '{') {
                const char *e = brace_end(p + 1);
                if (!e || e >= end)
                    return false;
                ok = param_value(p + 1, (size_t)(e - p - 1), out);
                s = e + 1;
            } else if (*p == '?' || (*p >= '1' && *p <= '9')) {
                ok = sb_adds(out, var_value(p, 1, tmp, sizeof tmp));
                s = p + 1;
            } else if (name_start(*p)) {
                const char *e = p;
                while (e < end && name_char(*e))
                    e++;
                ok = sb_adds(out, var_value(p, (size_t)(e - p), tmp, sizeof tmp));
                s = e;
            } else {
                ok = sb_add(out, s, 1);
                s++;
            }
            if (!ok)
                return false;
            continue;
        }
        if (!sb_add(out, s, 1))
            return false;
        s++;
    }
    return true;
}

// ---- 語の展開（分け直しとファイル名の展開）----

typedef struct {
    SBuf *b;            // 展開した語（NUL で区切って並べる）
    SBuf pat;           // 今の語のファイル名のパターン（引用された * ? [ ] \ は \ を前に付ける）
    bool glob;          // 今の語に、引用符の外の * ? [ がある
    bool do_glob;       // この語はファイル名に展開してよい
    size_t start;       // 今の語の始まり（b の中）
    bool started;       // 今の語がある（文字か引用符があった）
    Token *out;
    size_t *offs;
    int k, max;
    bool grow;          // out・offs は malloc したもので、足りなければ広げる（max まで）
    int cap;
    const Token *src;
} Expand;

// out・offs に 1 つ足せるようにする
static bool word_room(Expand *e)
{
    if (e->k == e->max)
        return false;
    if (!e->grow || e->k < e->cap)
        return true;
    int n = e->cap ? e->cap * 2 : 64;
    if (n > e->max)
        n = e->max;
    Token *o = realloc(e->out, sizeof *o * (size_t)n);
    if (!o)
        return false;
    e->out = o;
    size_t *f = realloc(e->offs, sizeof *f * (size_t)n);
    if (!f)
        return false;
    e->offs = f;
    e->cap = n;
    return true;
}

static bool push_word(Expand *e, size_t at)
{
    if (!word_room(e))
        return false;
    e->out[e->k] = *e->src;
    e->offs[e->k] = at;
    e->k++;
    return true;
}

static int cmp_str(const void *a, const void *b)
{
    return strcmp(*(char *const *)a, *(char *const *)b);
}

static bool emit_word(Expand *e)
{
    if (!e->started) {
        e->pat.len = 0;
        e->glob = false;
        return true;
    }
    bool ok = true;
    if (e->glob && e->do_glob && e->pat.p) {
        glob_t g;
        int r = glob(e->pat.p, 0, nullptr, &g);
        if (r == 0 && g.gl_pathc > 0) {
            e->b->len = e->start;           // パターンの代わりに、合ったものを並べる（名前の順。glob が並べる）
            qsort(g.gl_pathv, g.gl_pathc, sizeof(char *), cmp_str);
            for (size_t i = 0; ok && i < g.gl_pathc; i++) {
                size_t at = e->b->len;
                ok = sb_adds(e->b, g.gl_pathv[i]) && sb_add(e->b, "", 1) && push_word(e, at);
            }
            globfree(&g);
            e->start = e->b->len;
            e->started = false;
            e->pat.len = 0;
            e->glob = false;
            return ok;
        }
        if (r == 0)
            globfree(&g);
    }
    ok = sb_add(e->b, "", 1) && push_word(e, e->start);
    e->start = e->b->len;
    e->started = false;
    e->pat.len = 0;
    if (e->pat.p)
        e->pat.p[0] = '\0';
    e->glob = false;
    return ok;
}

// 1 文字を足す（quoted なら、ファイル名の展開では文字どおり）
static bool add_char(Expand *e, char c, bool quoted)
{
    e->started = true;
    if (!sb_add(e->b, &c, 1))
        return false;
    if (quoted && (glob_char(c) || c == ']' || c == '\\'))
        return sb_add(&e->pat, "\\", 1) && sb_add(&e->pat, &c, 1);
    if (!quoted && glob_char(c))
        e->glob = true;
    if (!quoted && c == '\\')
        return sb_add(&e->pat, "\\\\", 2);
    return sb_add(&e->pat, &c, 1);
}

// 展開した値を足す。split なら空白で語に分ける（引用符の外）。引用符の中なら、空でも語になる
static bool add_value(Expand *e, const char *v, bool quoted, bool split)
{
    if (quoted || !split) {
        if (quoted)
            e->started = true;
        for (; *v; v++)
            if (!add_char(e, *v, quoted))
                return false;
        return true;
    }
    for (; *v; v++) {
        if (*v == ' ' || *v == '\t' || *v == '\n') {
            if (!emit_word(e))
                return false;
        } else if (!add_char(e, *v, false)) {
            return false;
        }
    }
    return true;
}

// ---- {a,b}・{1..3} ----

// s の中の、印の中でない次の文字へ（印の中身・M_LIT の次の文字は飛ばす）
static const char *skip_mark(const char *p)
{
    char c = *p;
    if (c == M_VAR || c == M_QVAR)
        return strchr(p, M_END);
    if (c == M_CMD || c == M_QCMD || c == M_PARAM || c == M_QPARAM || c == M_ARITH)
        return strchr(p, M_CEND);
    if (c == M_LIT)
        return p + 1;
    return p;
}

#define BRACE_MAX 1024      // 1 つの語から作る語の数

static bool brace_out(char ***list, int *n, int *cap, const char *s, size_t len)
{
    if (*n == BRACE_MAX)
        return false;
    if (*n == *cap) {
        int c = *cap ? *cap * 2 : 8;
        char **p = realloc(*list, (size_t)c * sizeof(char *));
        if (!p)
            return false;
        *list = p;
        *cap = c;
    }
    char *d = strndup(s, len);
    if (!d)
        return false;
    (*list)[(*n)++] = d;
    return true;
}

static bool brace_expand_into(const char *s, char ***list, int *n, int *cap);

// {x..y[..step]} の範囲（数か 1 文字）。なっていなければ false
static bool brace_range(const char *pre, size_t plen, const char *in, size_t ilen, const char *post, char ***list,
                        int *n, int *cap, bool *ok)
{
    char body[64];
    if (ilen >= sizeof body)
        return false;
    memcpy(body, in, ilen);
    body[ilen] = '\0';
    char *d1 = strstr(body, "..");
    if (!d1)
        return false;
    *d1 = '\0';
    char *a = body, *b = d1 + 2, *st = strstr(b, "..");
    long step = 1;
    if (st) {
        *st = '\0';
        char *e;
        step = strtol(st + 2, &e, 10);
        if (*e || st[2] == '\0')
            return false;
        if (step < 0)
            step = -step;
        if (step == 0)
            step = 1;
    }
    char *ea, *eb;
    long x = strtol(a, &ea, 10), y = strtol(b, &eb, 10);
    bool num = *a && *b && !*ea && !*eb;
    bool chr = !num && a[0] && !a[1] && b[0] && !b[1];
    if (!num && !chr)
        return false;
    if (chr)
        x = (unsigned char)a[0], y = (unsigned char)b[0];
    int width = 0;      // {01..10} は 0 で桁をそろえる
    if (num && ((a[0] == '0' && a[1]) || (a[0] == '-' && a[1] == '0') || (b[0] == '0' && b[1]) ||
                (b[0] == '-' && b[1] == '0')))
        width = (int)(strlen(a) > strlen(b) ? strlen(a) : strlen(b));
    for (long v = x;; v += x <= y ? step : -step) {
        if ((x <= y && v > y) || (x > y && v < y))
            break;
        char item[32];
        if (chr)
            snprintf(item, sizeof item, "%c", (char)v);
        else
            snprintf(item, sizeof item, "%0*ld", width, v);
        size_t len = plen + strlen(item) + strlen(post);
        char *t = malloc(len + 1);
        if (!t) {
            *ok = false;
            return true;
        }
        memcpy(t, pre, plen);
        strcpy(t + plen, item);
        strcat(t, post);
        *ok = brace_expand_into(t, list, n, cap);
        free(t);
        if (!*ok)
            return true;
    }
    return true;
}

// s の最初の展開できる { … } を開いて、できた語を list に（さらに中・後ろの { } も開く）
static bool brace_expand_into(const char *s, char ***list, int *n, int *cap)
{
    for (const char *p = s; *p; p++) {
        p = skip_mark(p);
        if (!p)
            break;
        if (*p != '{')
            continue;
        // 対応する } と、深さ 1 の , を探す
        int depth = 0;
        const char *commas[BRACE_MAX];
        int nc = 0;
        const char *q = p;
        for (; *q; q++) {
            q = skip_mark(q);
            if (!q)
                break;
            if (*q == '{')
                depth++;
            else if (*q == '}' && --depth == 0)
                break;
            else if (*q == ',' && depth == 1 && nc < BRACE_MAX)
                commas[nc++] = q;
        }
        if (!q || *q != '}')
            break;
        size_t plen = (size_t)(p - s);
        const char *post = q + 1;
        if (nc == 0) {
            bool ok = true;
            if (brace_range(s, plen, p + 1, (size_t)(q - p - 1), post, list, n, cap, &ok))
                return ok;
            continue;   // {x} は開かない（後ろの { を探す）
        }
        const char *start = p + 1;
        for (int i = 0; i <= nc; i++) {
            const char *end = i < nc ? commas[i] : q;
            size_t ilen = (size_t)(end - start);
            char *t = malloc(plen + ilen + strlen(post) + 1);
            if (!t)
                return false;
            memcpy(t, s, plen);
            memcpy(t + plen, start, ilen);
            strcpy(t + plen + ilen, post);
            bool ok = brace_expand_into(t, list, n, cap);
            free(t);
            if (!ok)
                return false;
            start = end + 1;
        }
        return true;
    }
    return brace_out(list, n, cap, s, strlen(s));
}

// ---- 語の展開 ----

// 1 つの語（raw は印付きの文字）を e に足す（語の区切りは emit_word。最後の語は呼んだ側が emit）
static bool expand_one(Expand *e, const char *raw, bool split)
{
    bool ok = true;
    char tmp[128];
    for (const char *p = raw; *p && ok; p++) {
        char c = *p;
        if (c == M_QUOTE) {
            e->started = true;
        } else if (c == M_LIT) {
            p++;
            ok = add_char(e, *p, true);
        } else if (c == M_VAR || c == M_QVAR) {
            const char *end = strchr(p, M_END);
            if (c == M_QVAR && end == p + 2 && p[1] == '@') {
                // "$@": 引数を 1 つずつの語に（前後の文字は最初・最後の語に付く）
                for (int i = 0; ok && i < pos_argc; i++) {
                    if (i > 0) {
                        e->started = true;
                        ok = emit_word(e);
                    }
                    if (ok)
                        ok = add_value(e, pos_argv[i], true, false);
                }
            } else {
                ok = add_value(e, var_value(p + 1, (size_t)(end - p - 1), tmp, sizeof tmp), c == M_QVAR, split);
            }
            p = end;
        } else if (c == M_CMD || c == M_QCMD || c == M_PARAM || c == M_QPARAM || c == M_ARITH) {
            const char *end = strchr(p, M_CEND);
            SBuf v = {0};
            if (c == M_CMD || c == M_QCMD) {
                char *cmd = strndup(p + 1, (size_t)(end - p - 1));
                v.p = cmd ? capture(cmd) : nullptr;
                free(cmd);
                ok = v.p != nullptr;
            } else if (c == M_ARITH) {
                ok = arith_value(p + 1, (size_t)(end - p - 1), &v);
            } else {
                ok = param_value(p + 1, (size_t)(end - p - 1), &v);
            }
            if (ok)
                ok = add_value(e, v.p ? v.p : "", c == M_QCMD || c == M_QPARAM, split);
            free(v.p);
            p = end;
        } else {
            ok = add_char(e, c, false);
        }
    }
    return ok;
}

// 語を展開して *out に（展開のない語はそのまま。*out は malloc したもので、呼んだ側が free。だめでも free する）。
// 展開した語の文字は *mem（malloc。呼んだ側が free）。語の数（-1 = だめ。exp_failed が立っていれば展開の誤り）
static int expand_tokens(const Token *in, int n, Token **out, char **mem)
{
    SBuf b = {0};
    Expand e = {.b = &b, .max = MAX_WORDS, .grow = true};
    uint8_t *from_buf = nullptr;    // 語ごとに、b の中の文字か（e.offs が正しいもの）
    int nfrom = 0;
    bool ok = true;
    *mem = nullptr;
    for (int i = 0; ok && i < n; i++) {
        if (in[i].kind != T_WORD || !in[i].has_exp) {
            if (!word_room(&e)) {
                ok = false;
                break;
            }
            e.out[e.k++] = in[i];
            continue;
        }
        // 分け直さない・ファイル名にしない・{a,b} を開かない: 代入の形、リダイレクトの行き先
        bool redirect = i > 0 && is_redirect(in[i - 1].kind) && in[i - 1].kind != T_DUP;
        bool split = !in[i].assign && !redirect;
        e.do_glob = split;
        e.src = &in[i];
        int first = e.k;
        char **alts = nullptr;
        int nalt = 0, capalt = 0;
        if (in[i].brace && split)
            ok = brace_expand_into(in[i].s, &alts, &nalt, &capalt);
        else
            ok = brace_out(&alts, &nalt, &capalt, in[i].s, strlen(in[i].s));
        for (int k = 0; ok && k < nalt; k++) {
            e.start = b.len;
            e.started = false;
            e.glob = false;
            e.pat.len = 0;
            ok = expand_one(&e, alts[k], split) && emit_word(&e);
        }
        for (int k = 0; k < nalt; k++)
            free(alts[k]);
        free(alts);
        if (ok && e.k > nfrom) {
            uint8_t *f = realloc(from_buf, (size_t)e.cap);
            if (!f) {
                ok = false;
                break;
            }
            from_buf = f;
            memset(from_buf + nfrom, 0, (size_t)(e.k - nfrom));
            for (int k = first; k < e.k; k++)
                from_buf[k] = 1;
            nfrom = e.k;
        }
    }
    free(e.pat.p);
    if (!ok) {
        if (!exp_failed)
            fprintf(stderr, "too many words\n");
        free(b.p);
        free(e.offs);
        free(from_buf);
        *out = e.out;
        return -1;
    }
    for (int k = 0; k < nfrom; k++)
        if (from_buf[k])
            e.out[k].s = b.p + e.offs[k];
    free(e.offs);
    free(from_buf);
    *out = e.out;
    *mem = b.p;
    return e.k;
}

// 1 つの語を、分け直さず・ファイル名にせずに展開する（case の語とパターン）。pattern なら fnmatch の
// パターン（引用された * ? [ ] \ に \ を付けたもの）。malloc した文字列（だめなら NULL）
static char *expand_single(const Token *t, bool pattern)
{
    if (!t->has_exp)
        return strdup(t->s);
    SBuf b = {0};
    size_t off;
    Token out;
    Expand e = {.b = &b, .out = &out, .offs = &off, .max = 1, .src = t};
    char *r = nullptr;
    if (expand_one(&e, t->s, false))
        r = strdup(pattern ? (e.pat.p ? e.pat.p : "") : (b.p ? b.p : ""));
    free(e.pat.p);
    free(b.p);
    return r;
}

// ---- 実行 ----

// 1 つのコマンドを動かす（組み込みのコマンド、/apps のアプリ）。perf からも使う（shell.h）
static int call_function(int fi, int argc, char **argv);

static int run_command(int argc, char **argv)
{
    int f = func_find(argv[0]);     // 関数がいちばん先（bash と同じ）
    if (f >= 0)
        return call_function(f, argc, argv);
    int i = find_builtin(argv[0]);
    if (i >= 0) {
        fflush(stdout);
        // カーネルのコマンドはカーネルの関数で（確保・Ctrl-C の扱いをカーネルが決める。os/kernel/kcmd.c）
        int r = i < NSHELL_CMDS ? cmd_at(i)->fn(argc, argv) : monocs_kcmd(argc, argv);
        errno = 0;
        if (fflush(stdout) == EOF || ferror(stdout)) {     // リダイレクト先に書けなかった（bash と同じ文）
            fprintf(stderr, "%s: write error: %s\n", argv[0], strerror(errno ? errno : EIO));
            clearerr(stdout);
            if (r == 0)
                r = 1;
        }
        return r;
    }
    char path[LINE_MAX_LEN];
    if (find_app(argv[0], path, sizeof(path))) {
        // argv[0] は打った名前のまま（Linux のシェルと同じ: awk のエラーの文は「awk: …」）。プログラムの場所は path で渡す
        fflush(stdout);
        return monocs_run(path, argc, argv);    // ソースならその場でコンパイル（キャッシュあり）
    }
    fprintf(stderr, "%s: コマンドがありません（help で一覧）\n", argv[0]);
    return 127;
}

typedef struct {
    char **argv;                // 語の数だけ（malloc。stage_free）
    int argc;
    char **assign;              // コマンドの前の NAME=値
    int nassign;
    Token *redir;               // リダイレクト（書いた順。kind・fd・to と、行き先のパス・ヒアドキュメントの本文は s）
    int nredir;
} Stage;

// 繰り返しと中断: break・continue の残りの段数、動いている繰り返しの深さ、Ctrl-C
static int loop_depth, brk_count, cont_count;
static unsigned intr_mark;      // この行を始めたときの、アプリのないときの Ctrl-C の数（intr_count）
static volatile sig_atomic_t inner_intr;    // 入れ子の対話のシェルに届いた Ctrl-C の数

// アプリのないときの Ctrl-C の数。いちばん外のシェルでは OS が数える。fd などの中で開いたシェルは、ふつうのアプリと
// 同じく SIGINT で届く（sigprocmask は、待つ所のない繰り返しでも受け取るため）
static unsigned intr_count(void)
{
    if (interactive && !outermost) {
        sigset_t none;
        sigemptyset(&none);
        sigprocmask(SIG_BLOCK, &none, nullptr);
    }
    return monocs_interrupt_count() + (unsigned)inner_intr;
}

static void on_sigint(int sig)
{
    (void)sig;
    inner_intr++;
}

// 行を途中でやめるか: break・continue の途中、アプリのないときの Ctrl-C（組み込みのコマンドだけの繰り返しも
// 止められるように）、Ctrl-C で止められたアプリ（130・131。bash と同じく、行の残りも動かさない）
static bool stop_now(void)
{
    return brk_count || cont_count || ret_pending || exit_pending || intr_count() != intr_mark || last_status == 130 ||
           last_status == 131;
}

// 展開した語（1 つのコマンドの分）を、引数・代入・リダイレクトに分ける。0、構文の誤りは 2
static void stage_free(Stage *s)
{
    free(s->argv);
    free(s->assign);
    free(s->redir);
    *s = (Stage){0};
}

static int build_stage(Token *t, int n, Stage *s)
{
    memset(s, 0, sizeof *s);
    s->argv = malloc(sizeof *s->argv * (size_t)(n + 1));
    s->assign = malloc(sizeof *s->assign * (size_t)(n + 1));
    s->redir = malloc(sizeof *s->redir * (size_t)(n + 1));
    if (!s->argv || !s->assign || !s->redir) {
        fprintf(stderr, "too many arguments\n");
        stage_free(s);
        return 2;
    }
    for (int i = 0; i < n; i++) {
        if (t[i].kind == T_WORD) {
            if (s->argc == 0 && t[i].assign) {
                s->assign[s->nassign++] = t[i].s;
                continue;
            }
            s->argv[s->argc++] = t[i].s;
            continue;
        }
        Token *r = &s->redir[s->nredir++];
        *r = t[i];
        if (r->kind == T_DUP)
            continue;
        if (i + 1 == n || t[i + 1].kind != T_WORD) {
            fprintf(stderr, "syntax error near '%s'\n", token_text(&t[i]));
            return 2;
        }
        r->s = t[++i].s;
    }
    s->argv[s->argc] = nullptr;
    return 0;
}

// ヒアドキュメントの本文を一時ファイル here に書く
static bool write_heredoc(const char *here, const char *text)
{
    FILE *f = fopen(here, "w");
    if (!f)
        return false;
    bool ok = fputs(text, f) >= 0;
    return fclose(f) == 0 && ok;
}

// リダイレクトを書いた順に効かせる（> F 2>&1 と 2>&1 > F は違う）。here はヒアドキュメントの一時ファイルの名前
static bool apply_redirects(const Stage *s, const char *here)
{
    for (int i = 0; i < s->nredir; i++) {
        const Token *r = &s->redir[i];
        const char *path = r->kind == T_HEREDOC ? here : r->s;
        bool ok = true;
        switch (r->kind) {
        case T_DUP:     ok = redir_dup(r->fd, r->to); break;
        case T_HEREDOC: ok = write_heredoc(here, r->s) && redir_in(here); break;
        case T_IN:      ok = redir_file(r->fd, path, O_RDONLY); break;
        default:        ok = redir_file(r->fd, path, O_WRONLY | O_CREAT | (r->kind == T_APPEND ? O_APPEND : O_TRUNC)); break;
        }
        if (ok)
            continue;
        if (r->kind == T_DUP)
            fprintf(stderr, "%d: %s\n", r->to, strerror(errno));
        else
            fprintf(stderr, "%s: %s\n", path, strerror(errno));
        return false;
    }
    return true;
}

static int exec_node(Parser *P, Node *n);
static int exec_compound(Parser *P, Node *n);

// パイプでつないだコマンド（N_PIPE の鎖か、1 つのコマンド）を動かす。最後のコマンドの終了状態
static int run_pipeline(Parser *P, Node *n)
{
    Node *stages[MAX_STAGES];
    int ns = 0;
    if (n->kind == N_PIPE) {
        for (Node *p = n; p; p = p->r) {
            if (ns == MAX_STAGES) {
                fprintf(stderr, "too many commands in a pipeline\n");
                return 2;
            }
            stages[ns++] = p->l;
        }
    } else {
        stages[ns++] = n;
    }
    int status = 0;
    char tmp[MAX_STAGES][48];
    int ntmp = 0;           // 名前を付けた段の数（途中で抜けることがある）
    for (int i = 0; i < ns; i++) {
        Node *c = stages[i];
        // 語は、その段を動かす直前に展開する
        Token *ex = nullptr;
        char *mem = nullptr;
        int a = c->kind == N_SIMPLE ? c->a : c->ra, b = c->kind == N_SIMPLE ? c->b : c->rb;
        subst_status = -1;
        exp_failed = false;
        int m = expand_tokens(P->t + a, b - a, &ex, &mem);
        Stage s = {0};
        int r = m < 0 ? 1 : build_stage(ex, m, &s);
        tmp_name(tmp[i], sizeof tmp[i], "pipe");
        ntmp = i + 1;
        if (r != 0) {
            stage_free(&s);
            free(mem);
            free(ex);
            status = r;
            break;
        }
        // パイプを先につなぎ、その上にコマンドのリダイレクトを重ねる（cmd > F | next の next は空の入力）
        char here[48];
        tmp_name(here, sizeof here, "here");
        const char *in = i > 0 ? tmp[i - 1] : nullptr, *out = i + 1 < ns ? tmp[i] : nullptr;
        bool ok = true;
        if ((in && !redir_in(in)) || (out && !redir_out(out))) {
            fprintf(stderr, "pipe: %s\n", strerror(errno));
            ok = false;
        }
        ok = ok && apply_redirects(&s, here);
        if (!ok) {
            status = 1;
        } else if (c->kind != N_SIMPLE) {
            // if・for・while: リダイレクトを土台にして中を動かす（中のコマンドが終わっても、この向け先に戻る）
            if (redir_push()) {
                status = exec_compound(P, c);
                redir_pop();
            } else {
                status = 1;
            }
        } else if (s.argc == 0) {
            // 代入だけ（NAME=値）: シェルの変数にする。$? は $(...) の値（なければ 0。bash と同じ）
            for (int k = 0; k < s.nassign; k++) {
                char *eq = strchr(s.assign[k], '=');
                *eq = '\0';
                set_var(s.assign[k], eq + 1);
                *eq = '=';
            }
            status = subst_status >= 0 ? subst_status : 0;
        } else {
            // コマンドの前の NAME=値: そのコマンドの間だけ環境変数にして、終わったら戻す（bash と同じ）
            char *saved[s.nassign + 1];
            for (int k = 0; k < s.nassign; k++) {
                char *eq = strchr(s.assign[k], '=');
                *eq = '\0';
                const char *old = getenv(s.assign[k]);
                saved[k] = old ? strdup(old) : nullptr;
                setenv(s.assign[k], eq + 1, 1);
                *eq = '=';
            }
            // 向け先を変えたときは、それを土台にして動かす（関数・sh・source の中のコマンドが終わっても、
            // この向け先に戻るように）
            if (in || out || s.nredir) {
                if (redir_push()) {
                    status = run_command(s.argc, s.argv);
                    redir_pop();
                } else {
                    status = 1;
                }
            } else {
                status = run_command(s.argc, s.argv);
            }
            for (int k = s.nassign - 1; k >= 0; k--) {
                char *eq = strchr(s.assign[k], '=');
                *eq = '\0';
                if (saved[k])
                    setenv(s.assign[k], saved[k], 1);
                else
                    unsetenv(s.assign[k]);
                *eq = '=';
                free(saved[k]);
            }
        }
        redir_end();
        for (int k = 0; k < s.nredir; k++)
            if (s.redir[k].kind == T_HEREDOC) {
                unlink(here);
                break;
            }
        stage_free(&s);
        free(mem);
        free(ex);
        if (status < 0)
            status = 1;     // 動かせなかった（コンパイルの誤りなど）
        status &= 0xFF;
        if (!ok)
            break;
    }
    for (int i = 0; i < ntmp && i + 1 < ns; i++)
        unlink(tmp[i]);
    return status;
}

// 繰り返しの 1 回が終わった後: true なら繰り返しをやめる（break、外の繰り返しへの continue、中断）
static bool loop_after_body(void)
{
    if (brk_count) {
        brk_count--;
        return true;
    }
    if (cont_count) {
        if (--cont_count > 0)
            return true;    // continue N: 外の繰り返しを続ける
        return false;
    }
    return stop_now();
}

static int exec_node(Parser *P, Node *n)
{
    // 後ろにリダイレクトのある if・for・{ }・( ) などは、パイプラインの段として向け先を決めてから動かす
    bool compound = n->kind != N_SIMPLE && n->kind != N_PIPE && n->kind != N_SEQ && n->kind != N_AND &&
                    n->kind != N_OR && n->kind != N_NOT && n->kind != N_TIME;
    if (compound && n->rb > n->ra) {
        int status = run_pipeline(P, n);
        last_status = status;
        return status;
    }
    return exec_compound(P, n);
}

static int exec_compound(Parser *P, Node *n)
{
    int status = 0;
    switch (n->kind) {
    case N_SEQ:
        status = exec_node(P, n->l);
        if (!stop_now())
            status = exec_node(P, n->r);
        return status;
    case N_AND:
    case N_OR:
        status = exec_node(P, n->l);
        if (!stop_now() && ((n->kind == N_AND) == (status == 0)))
            status = exec_node(P, n->r);
        return status;
    case N_NOT:
        status = !exec_node(P, n->l);
        last_status = status;
        return status;
    case N_TIME: {
        TimeMark t0, t1;
        time_mark(&t0);
        status = exec_node(P, n->l);
        time_mark(&t1);
        time_report(&t0, &t1, n->a);
        last_status = status;
        return status;
    }
    case N_IF:
        status = exec_node(P, n->l);
        if (stop_now())
            return status;
        if (status == 0)
            return exec_node(P, n->r);
        if (n->x)
            return exec_node(P, n->x);
        last_status = 0;
        return 0;
    case N_FOR: {
        // 語を先に展開する（in がなければ、位置の引数（ない）を回すので何もしない）
        Token *ex = nullptr;
        char *mem = nullptr;
        exp_failed = false;
        int m = n->for_in ? expand_tokens(P->t + n->wa, n->wb - n->wa, &ex, &mem) : 0;
        if (m < 0) {
            free(ex);
            last_status = 1;
            return 1;
        }
        const char *name = P->t[n->a].s;
        loop_depth++;
        status = 0;
        last_status = 0;
        for (int i = 0; i < m; i++) {
            set_var(name, ex[i].s);
            status = exec_node(P, n->r);
            if (loop_after_body())
                break;
        }
        loop_depth--;
        free(mem);
        free(ex);
        return status;
    }
    case N_WHILE:
    case N_UNTIL:
        loop_depth++;
        status = 0;
        for (;;) {
            int c = exec_node(P, n->l);
            if (stop_now()) {
                if (loop_after_body())
                    break;
                continue;
            }
            if ((c == 0) != (n->kind == N_WHILE))
                break;
            status = exec_node(P, n->r);
            if (loop_after_body())
                break;
        }
        loop_depth--;
        last_status = status;
        return status;
    case N_GROUP:
        return exec_node(P, n->l);
    case N_SUBSHELL: {
        // ( … ): 変数・関数・環境変数・カレントディレクトリを、終わったら戻す
        char cwd[512];
        bool have_cwd = getcwd(cwd, sizeof cwd) != nullptr;
        ShellSaved saved;
        shell_save(&saved, true, true);
        int depth = loop_depth;
        loop_depth = 0;
        subshell_depth++;
        status = take_exit(exec_node(P, n->l));
        subshell_depth--;
        loop_depth = depth;
        brk_count = cont_count = 0;
        shell_restore(&saved);
        if (have_cwd)
            chdir(cwd);
        last_status = status;
        return status;
    }
    case N_CASE: {
        exp_failed = false;
        char *word = expand_single(&P->t[n->a], false);
        status = 0;
        bool matched = false;
        for (Node *it = n->x; word && it && !matched; it = it->x) {
            for (int k = it->wa; k < it->wb && !matched; k++) {
                if (P->t[k].kind != T_WORD)
                    continue;
                char *pat = expand_single(&P->t[k], true);
                matched = pat && fnmatch(pat, word, 0) == 0;
                free(pat);
            }
            if (matched && it->l)
                status = exec_node(P, it->l);
        }
        free(word);
        last_status = status;
        return status;
    }
    case N_FUNCDEF: {
        // 本体を元の文の文字列で覚える
        const Token *a = &P->t[n->wa], *b = &P->t[n->wb - 1];
        func_set(P->t[n->a].s, P->text + a->off, (size_t)(b->end - a->off));
        last_status = 0;
        return 0;
    }
    default:    // N_SIMPLE、N_PIPE
        status = run_pipeline(P, n);
        last_status = status;
        return status;
    }
}

// ---- 関数を呼ぶ ----

// local で変えた変数（関数が終わったら戻す）
typedef struct {
    char *name;
    char *env_old;      // 前の環境変数の値（なければ NULL）
    char *var_old;      // 前のシェルの変数の値（なければ NULL）
} LocalSave;
static LocalSave *locals;
static int nlocals, caplocals;

static int call_function(int fi, int argc, char **argv)
{
    if (func_depth >= 100) {
        fprintf(stderr, "%s: maximum function nesting level exceeded\n", argv[0]);
        return 1;
    }
    char *body = strdup(funcs[fi].body);    // 中で定義し直しても困らないように
    if (!body)
        return 1;
    char **old_pos;
    int old_posc;
    pos_set(argc - 1, argv + 1, &old_pos, &old_posc);
    int local_mark = nlocals;
    func_depth++;
    int status = run_text(body);
    func_depth--;
    if (ret_pending) {
        status = ret_status;
        ret_pending = false;
    }
    // local を戻す（新しいものから）
    while (nlocals > local_mark) {
        LocalSave *l = &locals[--nlocals];
        if (l->env_old)
            setenv(l->name, l->env_old, 1);
        else
            unsetenv(l->name);
        if (l->var_old)
            svar_set(l->name, l->var_old);
        else
            svar_unset(l->name);
        free(l->name);
        free(l->env_old);
        free(l->var_old);
    }
    pos_free(pos_argv, pos_argc);
    pos_argv = old_pos;
    pos_argc = old_posc;
    free(body);
    last_status = status;
    return status;
}

// local NAME[=値]...: この関数の間だけの変数
static int cmd_local(int argc, char **argv)
{
    if (func_depth == 0) {
        fprintf(stderr, "local: can only be used in a function\n");
        return 1;
    }
    for (int i = 1; i < argc; i++) {
        char *eq = strchr(argv[i], '=');
        size_t nl = eq ? (size_t)(eq - argv[i]) : strlen(argv[i]);
        char name[128];
        snprintf(name, sizeof name, "%.*s", (int)nl, argv[i]);
        if (!name_start(name[0])) {
            fprintf(stderr, "local: '%s': not a valid identifier\n", argv[i]);
            return 1;
        }
        if (nlocals == caplocals) {
            int cap = caplocals ? caplocals * 2 : 8;
            LocalSave *p = realloc(locals, (size_t)cap * sizeof *p);
            if (!p)
                return 1;
            locals = p;
            caplocals = cap;
        }
        const char *e = getenv(name), *v = svar_get(name);
        locals[nlocals++] = (LocalSave){strdup(name), e ? strdup(e) : nullptr, v ? strdup(v) : nullptr};
        if (eq)
            set_var(name, eq + 1);
        else if (!e && !v)
            svar_set(name, "");
    }
    return 0;
}

// ファイルを読む（malloc。だめなら NULL を返してエラーを出す）
static char *read_script(const char *cmd, const char *path)
{
    FILE *f = fopen(path, "r");
    if (!f) {
        fprintf(stderr, "%s: %s: %s\n", cmd, path, strerror(errno));
        return nullptr;
    }
    SBuf b = {0};
    char buf[1024];
    size_t k;
    while ((k = fread(buf, 1, sizeof buf, f)) > 0)
        if (!sb_add(&b, buf, k))
            break;
    fclose(f);
    if (!b.p)
        sb_add(&b, "", 0);
    // 先頭の #!… の行は注釈（# なので、そのままでよい）
    return b.p;
}

// source FILE [ARG...]・. FILE: 今のシェルで動かす（変数・関数・cd が残る）
static int cmd_source(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr, "%s: filename argument required\n", argv[0]);
        return 2;
    }
    char *text = read_script(argv[0], argv[1]);
    if (!text)
        return 1;
    char **old_pos = nullptr;
    int old_posc = 0;
    bool args = argc > 2;
    if (args)
        pos_set(argc - 2, argv + 2, &old_pos, &old_posc);
    int status = run_text(text);
    if (args) {
        pos_free(pos_argv, pos_argc);
        pos_argv = old_pos;
        pos_argc = old_posc;
    }
    free(text);
    return status;
}

// eval [ARG...]: 引数を空白でつないで、今のシェルの文として読み直して動かす（中の break・return・exit は外に効く）
static int cmd_eval(int argc, char **argv)
{
    static int depth;
    int i = 1;
    if (i < argc && !strcmp(argv[i], "--")) {
        i++;
    } else if (i < argc && argv[i][0] == '-' && argv[i][1]) {
        fprintf(stderr, "eval: %s: invalid option\nusage: eval [ARG...]\n", argv[i]);
        return 2;
    }
    if (depth >= 100) {
        fprintf(stderr, "eval: maximum eval nesting level exceeded\n");
        return 1;
    }
    SBuf b = {0};
    bool ok = sb_add(&b, "", 0);
    for (int first = i; ok && i < argc; i++)
        ok = (i == first || sb_add(&b, " ", 1)) && sb_add(&b, argv[i], strlen(argv[i]));
    int status = 1;
    if (ok) {
        depth++;
        status = run_here(b.p);
        depth--;
    } else {
        fprintf(stderr, "eval: %s\n", strerror(ENOMEM));
    }
    free(b.p);
    return status;
}

// sh FILE [ARG...]・sh -c 'コマンド' [ARG0 ARG...]: 別のシェルとして動かす（変数・関数・cd を戻す。export
// していない変数・関数は見えない。Linux の sh と同じ）
static int cmd_sh(int argc, char **argv)
{
    char *text = nullptr;
    int first = 2;
    if (argc == 1 || !strcmp(argv[1], "-i") || !strcmp(argv[1], "-l"))
        return monocs_run("/usr/bin/sh", argc, argv);   // 新しいシェル（変数・cd は、終わったら戻る）
    if (argc >= 3 && !strcmp(argv[1], "-c")) {
        text = strdup(argv[2]);
        first = 4;      // sh -c CMD ARG0 ARG1...（$1 は ARG1）
    } else if (argc >= 2 && argv[1][0] != '-') {
        text = read_script(argv[0], argv[1]);
    } else {
        fprintf(stderr, "usage: sh [FILE [ARG...]] / sh -c COMMAND [ARG0 ARG...]\n");
        return 2;
    }
    if (!text)
        return 127;
    char cwd[512];
    bool have_cwd = getcwd(cwd, sizeof cwd) != nullptr;
    ShellSaved saved;
    shell_save(&saved, false, true);
    if (argc > first)
        pos_set(argc - first, argv + first, nullptr, nullptr);
    int depth = func_depth;
    func_depth = 0;
    nest++;
    int status = take_exit(run_text(text));
    nest--;
    func_depth = depth;
    ret_pending = false;
    shell_restore(&saved);
    if (have_cwd)
        chdir(cwd);
    free(text);
    return status;
}

// return [N]
static int cmd_return(int argc, char **argv)
{
    if (func_depth == 0) {
        fprintf(stderr, "return: can only 'return' from a function\n");
        return 1;
    }
    ret_status = argc > 1 ? atoi(argv[1]) & 0xFF : last_status;
    ret_pending = true;
    return ret_status;
}

// shift [N]
static int cmd_shift(int argc, char **argv)
{
    int k = argc > 1 ? atoi(argv[1]) : 1;
    if (k < 0 || k > pos_argc)
        return 1;
    for (int i = 0; i < k; i++)
        free(pos_argv[i]);
    memmove(pos_argv, pos_argv + k, sizeof(char *) * (size_t)(pos_argc - k));
    pos_argc -= k;
    return 0;
}

// set -- ARG...（位置の引数を変える）、set（変数の一覧）。ほかのオプション（-e など）はない
static int cmd_set(int argc, char **argv)
{
    if (argc == 1) {
        extern char **environ;
        for (char **e = environ; e && *e; e++)
            printf("%s\n", *e);
        for (int i = 0; i < nsvars; i++)
            printf("%s=%s\n", svars[i].name, svars[i].value);
        return 0;
    }
    if (!strcmp(argv[1], "--")) {
        pos_set(argc - 2, argv + 2, nullptr, nullptr);
        return 0;
    }
    fprintf(stderr, "set: %s: options are not supported (only set -- ARG...)\n", argv[1]);
    return 2;
}

// 文を切り分けて木にする。成功で 0（*root は空の文なら NULL）、TOK_ERROR・TOK_INCOMPLETE
typedef struct {
    Parser p;
    char *words;
} Parsed;

static int parse_text(const char *text, Parsed *pd, Node **root)
{
    size_t len = strlen(text);
    size_t wsize = len * 3 + 16;   // 引用符を外した語と、印と、語の終わりの NUL
    if (wsize < LINE_MAX_LEN * 2)
        wsize = LINE_MAX_LEN * 2;
    // 字句の数は文の長さを超えない（どの字句も 1 文字以上）。節は字句から作るので、字句の数の 4 倍を超えない。
    // 前は字句・節とも 512 個までで、長い sh のスクリプト（137 行）が「too many words」で動かなかった（2026-11-20）。
    // 節は互いに指し合うので、後から広げずに、字句に分けた後で要る分を取る
    int max_tok = len + 16 > MAX_TOKENS ? (int)(len + 16) : MAX_TOKENS;
    memset(pd, 0, sizeof *pd);
    pd->words = malloc(wsize);
    pd->p.t = malloc(sizeof(Token) * (size_t)max_tok);
    if (!pd->words || !pd->p.t)
        return TOK_ERROR;
    int n = tokenize_line(text, pd->p.t, max_tok, pd->words, wsize);
    if (n < 0)
        return n;
    pd->p.cap_nodes = n * 4 + 16 > MAX_NODES ? n * 4 + 16 : MAX_NODES;
    pd->p.nodes = malloc(sizeof(Node) * (size_t)pd->p.cap_nodes);
    if (!pd->p.nodes)
        return TOK_ERROR;
    pd->p.n = n;
    pd->p.text = text;
    *root = parse_list(&pd->p, nullptr);
    if (pd->p.err)
        return pd->p.err;
    return 0;
}

static void parsed_free(Parsed *pd)
{
    free(pd->words);
    free(pd->p.t);
    free(pd->p.nodes);
}

// 文（1 行か、改行を含む複数の行）を、今の繰り返しの中の続きとして動かす（eval）。最後の終了状態
static int run_here(const char *text)
{
    Parsed pd;
    Node *root = nullptr;
    int r = parse_text(text, &pd, &root);
    int status = 0;
    if (r == TOK_INCOMPLETE && !quiet_errors)
        fprintf(stderr, "syntax error: unexpected end of input\n");
    if (r != 0)
        status = last_status = 2;
    else if (root)
        status = exec_node(&pd.p, root);
    parsed_free(&pd);
    return status;
}

// 文を動かす。繰り返し・中断の状態は、この文の中だけ（入れ子の $(...)・system() は外のものを持ち越さない）
static int run_text(const char *text)
{
    int depth = loop_depth, brk = brk_count, cont = cont_count;
    unsigned mark = intr_mark;
    loop_depth = brk_count = cont_count = 0;
    intr_mark = intr_count();
    int status = run_here(text);
    if (intr_count() != intr_mark) {     // アプリのないところで Ctrl-C（bash と同じく 130）
        fflush(stdout);
        fprintf(stderr, "^C\n");   // 画面に（リダイレクトしたファイルに混ぜない）
        status = last_status = 130;
    }
    loop_depth = depth;
    brk_count = brk;
    cont_count = cont;
    intr_mark = mark;
    return status;
}

static int run_line(const char *line)
{
    return run_text(line);
}

// text の続きがいるか（if が閉じていない、引用符が閉じていない、行の終わりが | && || \ など）
static bool text_incomplete(const char *text)
{
    Parsed pd;
    Node *root;
    quiet_errors = true;
    int r = parse_text(text, &pd, &root);
    quiet_errors = false;
    parsed_free(&pd);
    return r == TOK_INCOMPLETE;
}

// ---- test・[・break・continue ----

static bool test_unary(const char *op, const char *arg, int *err)
{
    struct stat st;
    if (!strcmp(op, "-n"))
        return *arg != '\0';
    if (!strcmp(op, "-z"))
        return *arg == '\0';
    if (!strcmp(op, "-t"))
        return *arg >= '0' && *arg <= '9' && isatty(atoi(arg));   // その番号が端末か
    bool ok = stat(arg, &st) == 0;
    if (!strcmp(op, "-e") || !strcmp(op, "-r") || !strcmp(op, "-x"))
        return ok;
    if (!strcmp(op, "-f"))
        return ok && S_ISREG(st.st_mode);
    if (!strcmp(op, "-d"))
        return ok && S_ISDIR(st.st_mode);
    if (!strcmp(op, "-s"))
        return ok && st.st_size > 0;
    if (!strcmp(op, "-w"))
        return ok && (st.st_mode & 0200);
    if (!strcmp(op, "-L") || !strcmp(op, "-h") || !strcmp(op, "-b") || !strcmp(op, "-c") || !strcmp(op, "-p") ||
        !strcmp(op, "-S"))
        return false;
    *err = 1;
    return false;
}

static bool is_unary_op(const char *s)
{
    static const char *const ops[] = {"-n", "-z", "-e", "-r", "-x", "-f", "-d", "-s", "-w", "-L", "-h",
                                      "-b", "-c", "-p", "-S", "-t", nullptr};
    for (int i = 0; ops[i]; i++)
        if (!strcmp(s, ops[i]))
            return true;
    return false;
}

static bool is_binary_op(const char *s)
{
    static const char *const ops[] = {"=", "==", "!=", "<", ">", "-eq", "-ne", "-lt", "-le", "-gt", "-ge",
                                      "-nt", "-ot", nullptr};
    for (int i = 0; ops[i]; i++)
        if (!strcmp(s, ops[i]))
            return true;
    return false;
}

static bool test_int(const char *s, long long *v)
{
    while (*s == ' ')
        s++;
    char *end;
    *v = strtoll(s, &end, 10);
    while (*end == ' ')
        end++;
    return end != s && !*end;
}

static bool test_binary(const char *a, const char *op, const char *b, int *err)
{
    if (!strcmp(op, "=") || !strcmp(op, "=="))
        return !strcmp(a, b);
    if (!strcmp(op, "!="))
        return strcmp(a, b) != 0;
    if (!strcmp(op, "<"))
        return strcmp(a, b) < 0;
    if (!strcmp(op, ">"))
        return strcmp(a, b) > 0;
    if (!strcmp(op, "-nt") || !strcmp(op, "-ot")) {
        struct stat sa, sb;
        bool ha = stat(a, &sa) == 0, hb = stat(b, &sb) == 0;
        if (!strcmp(op, "-nt"))
            return ha && (!hb || sa.st_mtime > sb.st_mtime);
        return hb && (!ha || sa.st_mtime < sb.st_mtime);
    }
    long long x, y;
    if (!test_int(a, &x) || !test_int(b, &y)) {
        fprintf(stderr, "test: %s: integer expression expected\n", !test_int(a, &x) ? a : b);
        *err = 1;
        return false;
    }
    if (!strcmp(op, "-eq"))
        return x == y;
    if (!strcmp(op, "-ne"))
        return x != y;
    if (!strcmp(op, "-lt"))
        return x < y;
    if (!strcmp(op, "-le"))
        return x <= y;
    if (!strcmp(op, "-gt"))
        return x > y;
    return x >= y;
}

typedef struct {
    char **v;
    int n, i;
    int err;
} TestArgs;

static bool test_or(TestArgs *t);

static bool test_primary(TestArgs *t)
{
    if (t->i >= t->n) {
        t->err = 1;
        return false;
    }
    const char *a = t->v[t->i];
    if (!strcmp(a, "!")) {
        t->i++;
        return !test_primary(t);
    }
    if (!strcmp(a, "(") && t->n - t->i >= 3) {
        t->i++;
        bool r = test_or(t);
        if (t->i >= t->n || strcmp(t->v[t->i], ")")) {
            t->err = 1;
            return false;
        }
        t->i++;
        return r;
    }
    if (t->n - t->i >= 3 && is_binary_op(t->v[t->i + 1])) {
        bool r = test_binary(a, t->v[t->i + 1], t->v[t->i + 2], &t->err);
        t->i += 3;
        return r;
    }
    if (is_unary_op(a) && t->n - t->i >= 2) {
        bool r = test_unary(a, t->v[t->i + 1], &t->err);
        t->i += 2;
        return r;
    }
    t->i++;
    return *a != '\0';
}

static bool test_and(TestArgs *t)
{
    bool r = test_primary(t);
    while (t->i < t->n && !strcmp(t->v[t->i], "-a")) {
        t->i++;
        bool s = test_primary(t);
        r = r && s;
    }
    return r;
}

static bool test_or(TestArgs *t)
{
    bool r = test_and(t);
    while (t->i < t->n && !strcmp(t->v[t->i], "-o")) {
        t->i++;
        bool s = test_and(t);
        r = r || s;
    }
    return r;
}

// test EXPR・[ EXPR ]（POSIX の test。-e -f -d -s -n -z -r -w -x、= != < >、-eq -ne -lt -le -gt -ge、-nt -ot、
// ! -a -o ( )）。真なら 0、偽なら 1、誤りは 2
static int cmd_test(int argc, char **argv)
{
    if (!strcmp(argv[0], "[")) {
        if (argc < 2 || strcmp(argv[argc - 1], "]")) {
            fprintf(stderr, "[: missing ']'\n");
            return 2;
        }
        argc--;
    }
    TestArgs t = {argv + 1, argc - 1, 0, 0};
    if (t.n == 0)
        return 1;
    bool r = test_or(&t);
    if (t.err || t.i != t.n) {
        if (!t.err || t.i != t.n)
            fprintf(stderr, "test: syntax error\n");
        return 2;
    }
    return r ? 0 : 1;
}

// break [N]・continue [N]
static int loop_count_arg(int argc, char **argv)
{
    int n = argc > 1 ? atoi(argv[1]) : 1;
    if (n < 1) {
        fprintf(stderr, "%s: %s: loop count out of range\n", argv[0], argv[1]);
        return -1;
    }
    if (loop_depth == 0) {
        fprintf(stderr, "%s: only meaningful in a 'for', 'while', or 'until' loop\n", argv[0]);
        return 0;
    }
    return n > loop_depth ? loop_depth : n;
}

static int cmd_break(int argc, char **argv)
{
    int n = loop_count_arg(argc, argv);
    if (n > 0)
        brk_count = n;
    return n < 0 ? 1 : 0;
}

static int cmd_continue(int argc, char **argv)
{
    int n = loop_count_arg(argc, argv);
    if (n > 0)
        cont_count = n;
    return n < 0 ? 1 : 0;
}

// /root/.profile（ログインのシェル: sh -l か、argv[0] が - で始まる。カーネルが起動の最後に動かすもの）: コマンドとして
// 動かす（export PATH=... など。Linux の .profile と同じ。# は注釈。if・for などは複数の行にまたがってよい）
static void run_profile(void)
{
    FILE *profile = fopen("/root/.profile", "r");
    if (!profile)
        return;
    static char text[TEXT_MAX];
    char pl[LINE_MAX_LEN];
    text[0] = '\0';
    while (fgets(pl, sizeof(pl), profile)) {
        pl[strcspn(pl, "\r\n")] = '\0';
        if (strlen(text) + strlen(pl) + 2 > sizeof text) {
            fprintf(stderr, "/root/.profile: too long\n");
            text[0] = '\0';
            continue;
        }
        if (text[0])
            strcat(text, "\n");
        strcat(text, pl);
        if (!text_incomplete(text)) {
            run_line(text);
            text[0] = '\0';
        }
    }
    if (text[0])
        run_line(text);     // 閉じていないまま終わった（誤りを表示する）
    fclose(profile);
}

// 対話: プロンプトを出して 1 行ずつ読んで動かす。いちばん外のシェルは終わらない（telnet・ssh の exit はカーネルが接続を
// 閉じる）。ほかのプログラムの中で開いたシェル（sh、fd の「!」から sh など）は、exit か行頭の Ctrl-D で終わる
static int interactive_loop(void)
{
    char line[LINE_MAX_LEN];
    static char text[TEXT_MAX];     // 続きの行（if・for の中、閉じていない引用符、行の終わりの \）をつないだもの
    for (;;) {
        char cwd[LINE_MAX_LEN], prompt[LINE_MAX_LEN + 4];
        if (!getcwd(cwd, sizeof(cwd)))
            strcpy(cwd, "?");
        snprintf(prompt, sizeof(prompt), "%s> ", cwd);
        fflush(stdout);

        static const LineCompleter completer = {command_name};
        int n = line_edit(prompt, line, sizeof(line), &completer, true);
        if (n == LINE_EDIT_EOF && !outermost) {
            printf("exit\n");
            return last_status;
        }
        if (n == LINE_EDIT_EOF && monocs_console_logout())
            printf("logout\n");     // 行頭の Ctrl-D: telnet・ssh なら exit と同じ（bash と同じ）。シリアルでは何もしない
        if (n < 0)
            continue;
        line_edit_add_history(line);
        snprintf(text, sizeof text, "%s", line);
        // 続きがいる（if・for が閉じていない、引用符が閉じていない、行の終わりが | && || \）: "> " で続きを読む
        while (text_incomplete(text)) {
            int m = line_edit("> ", line, sizeof(line), &completer, true);
            if (m == LINE_EDIT_CANCEL) {
                text[0] = '\0';
                break;
            }
            if (m == LINE_EDIT_EOF) {
                fprintf(stderr, "syntax error: unexpected end of file\n");
                last_status = 2;
                monocs_shell_set_status(2);
                text[0] = '\0';
                break;
            }
            if (strlen(text) + strlen(line) + 2 > sizeof text) {
                fprintf(stderr, "too long\n");
                text[0] = '\0';
                break;
            }
            line_edit_add_history(line);
            strcat(text, "\n");
            strcat(text, line);
        }
        if (text[0])
            monocs_shell_set_status(run_line(text));
        if (exit_pending)
            return take_exit(0);
    }
}

// 標準入力（端末でないとき）を全部読む
static char *read_all_stdin(void)
{
    SBuf b = {0};
    char buf[4096];
    size_t k;
    while ((k = fread(buf, 1, sizeof buf, stdin)) > 0)
        if (!sb_add(&b, buf, k))
            break;
    if (!sb_add(&b, "", 1))
        return nullptr;
    return b.p;
}

int main(int argc, char **argv)
{
    setlocale(LC_ALL, "");
    redir_push();   // 土台の段（いちばん外の redir_end が戻す先）
    bool login = argv[0] && argv[0][0] == '-';
    int i = 1;
    while (i < argc && argv[i][0] == '-' && argv[i][1] && strcmp(argv[i], "-c") && strcmp(argv[i], "--")) {
        if (!strcmp(argv[i], "-l") || !strcmp(argv[i], "--login"))
            login = true;
        else if (strcmp(argv[i], "-i") && strcmp(argv[i], "-s")) {
            fprintf(stderr, "sh: %s: invalid option\n", argv[i]);
            return 2;
        }
        i++;
    }
    if (i < argc && !strcmp(argv[i], "--"))
        i++;
    if (i < argc) {
        // sh -c CMD [ARG0 ARG...] か sh FILE [ARG...]
        char *text;
        int first;
        if (!strcmp(argv[i], "-c")) {
            if (i + 1 >= argc) {
                fprintf(stderr, "sh: -c: option requires an argument\n");
                return 2;
            }
            text = strdup(argv[i + 1]);
            first = i + 3;      // sh -c CMD ARG0 ARG1...（$1 は ARG1）
        } else {
            text = read_script(argv[0], argv[i]);
            first = i + 1;
        }
        if (!text)
            return 127;
        if (login)
            run_profile();
        if (argc > first)
            pos_set(argc - first, argv + first, nullptr, nullptr);
        int status = take_exit(run_text(text));
        free(text);
        fflush(stdout);
        return status;
    }
    if (!isatty(0)) {
        // 端末でない標準入力（パイプ・ファイル）: スクリプトとして全部読んで動かす
        char *text = read_all_stdin();
        if (!text)
            return 1;
        if (login)
            run_profile();
        int status = take_exit(run_text(text));
        free(text);
        fflush(stdout);
        return status;
    }
    interactive = true;
    outermost = argv[0] && argv[0][0] == '-';
    if (!outermost)
        signal(SIGINT, on_sigint);
    if (login)
        run_profile();
    return exit_pending ? take_exit(0) : interactive_loop();
}
