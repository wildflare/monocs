// make [-C DIR] [目標] [変数=値 ...]（2026-11-16 にシェルの組み込みとして作り、2026-12-15 に /usr/bin に出した。
// docs/simplify.md の A2）: Monocs は make のコマンドを動かさない（Makefile を読んで、プログラムとその .c・オプションを
// 決めるだけ。makefile.c）。make は、選んだ目標と 変数=値 をフォルダの .monocs-make に覚え（引数なしなら忘れる）、
// 読んだ結果を .monocs-plan に書いて、コンパイルまで済ませる（run -n。誤りはここで出る。結果はコンパイルのキャッシュに
// 残る）。その後 ./プログラム・run DIR・名前だけ（PATH のフォルダなら）で、その選び方で動く。Linux で make posix
// してから ./lua するのと同じ流れ。make clean は覚えたものを忘れる。
//
// make --plan [DIR]: .monocs-plan だけを書き直す（カーネル（os/slimcc/plan.c）が、Makefile などが変わったときに呼ぶ）
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "makefile.h"

static char *path_in(const char *dir, const char *name)
{
    size_t n = strlen(dir) + strlen(name) + 2;
    char *p = malloc(n);
    if (p)
        snprintf(p, n, "%s%s%s", dir, strcmp(dir, "/") ? "/" : "", name);
    return p;
}

// Monocs の実行ファイル（cc -o が作るもの。先頭が "MONOCSX\0"）か
static bool is_executable(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return false;
    char head[8];
    bool ok = fread(head, 1, 8, f) == 8 && !memcmp(head, "MONOCSX", 8);
    fclose(f);
    return ok;
}

// 'TEXT'（シェルの引用。' は '\''）を b に足す
static void quote(char *b, size_t size, const char *text)
{
    size_t n = strlen(b);
    if (n + 1 < size)
        b[n++] = '\'';
    for (const char *c = text; *c && n + 5 < size; c++) {
        if (*c == '\'') {
            memcpy(b + n, "'\\''", 4);
            n += 4;
        } else {
            b[n++] = *c;
        }
    }
    if (n + 1 < size)
        b[n++] = '\'';
    b[n] = '\0';
}

// .monocs-make を前の中身に戻す（old が NULL なら消す）。old は解放する
static void restore_args(const char *path, char *old)
{
    if (old) {
        FILE *f = fopen(path, "w");
        if (f) {
            fputs(old, f);
            fclose(f);
        }
    } else {
        remove(path);
    }
    free(old);
}

// src（.c かフォルダ）をコンパイルして、つなげるかまで確かめ、キャッシュに入れる（実行ファイルは作らない。Monocs は
// ソースのまま動かすので、make は「作り方を選ぶ・誤りを先に見る・次の起動を速くする」だけ。2026-11-19）
static int build(const char *name, const char *src, int nsrcs)
{
    printf("make: compiling '%s' (%d file%s)\n", name, nsrcs, nsrcs == 1 ? "" : "s");
    fflush(stdout);
    char cmd[1200] = "run -n ";
    quote(cmd, sizeof cmd, src);
    int st = system(cmd);
    if (st != 0) {
        fprintf(stderr, "make: *** [%s] Error 1\n", name);
        return 2;
    }
    printf("make: '%s' is ready (run it with ./%s)\n", name, name);
    return 0;
}

// GNU make の暗黙の規則と同じく、目標 NAME に NAME.c があれば、それをコンパイルする（キャッシュに入れる。
// ./NAME で NAME.c が動く）。NAME.c がなければ -1
static int build_implicit(const char *dir, const char *name)
{
    if (strchr(name, '/') || strchr(name, '.'))
        return -1;
    char file[300];
    snprintf(file, sizeof file, "%s.c", name);
    char *src = path_in(dir, file);
    struct stat st;
    int r = src && stat(src, &st) == 0 && !S_ISDIR(st.st_mode) ? build(name, src, 1) : -1;
    free(src);
    return r;
}

// make --plan [DIR]
static int plan_only(const char *dir)
{
    MakeInfo mi;
    if (!make_read(dir, &mi)) {
        fprintf(stderr, "make: %s: no makefile found\n", dir);
        return 2;
    }
    bool ok = make_write_plan(dir, &mi);
    make_free(&mi);
    if (!ok) {
        fprintf(stderr, "make: %s/" MAKE_PLAN_FILE ": %s\n", dir, strerror(errno));
        return 2;
    }
    return 0;
}

int main(int argc, char **argv)
{
    char dir[512];
    if (!getcwd(dir, sizeof dir))
        return 2;
    if (argc >= 2 && !strcmp(argv[1], "--plan")) {
        if (argc >= 3)
            snprintf(dir, sizeof dir, "%s", argv[2]);
        return plan_only(dir);
    }
    char line[1024] = "";   // 覚える引数（引用符で囲む）
    const char *first_target = nullptr;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-C") && i + 1 < argc) {
            const char *d = argv[++i];
            char tmp[512];
            snprintf(tmp, sizeof tmp, "%s%s%s", d[0] == '/' ? "" : dir, d[0] == '/' || !strcmp(dir, "/") ? "" : "/", d);
            snprintf(dir, sizeof dir, "%s", tmp);
            continue;
        }
        if (argv[i][0] == '-')
            continue;       // -j・-s などは使わない
        if (!strchr(argv[i], '=') && !first_target)
            first_target = argv[i];
        if (line[0])
            strncat(line, " ", sizeof line - strlen(line) - 1);
        quote(line, sizeof line, argv[i]);
    }
    char *args_path = path_in(dir, MAKE_ARGS_FILE), *plan_path = path_in(dir, MAKE_PLAN_FILE);
    if (!args_path || !plan_path)
        return 2;
    MakeInfo mi;
    if (!make_read(dir, &mi)) {
        // Makefile がない: 目標ごとに NAME.c（暗黙の規則）。目標がなければ GNU make と同じく誤り
        bool any_target = false;
        for (int i = 1; i < argc; i++) {
            if (!strcmp(argv[i], "-C")) {
                i++;
                continue;
            }
            if (argv[i][0] == '-' || strchr(argv[i], '='))
                continue;
            any_target = true;
            int r = build_implicit(dir, argv[i]);
            if (r < 0) {
                fprintf(stderr, "make: *** No rule to make target '%s'.  Stop.\n", argv[i]);
                return 2;
            }
            if (r)
                return r;
        }
        if (any_target)
            return 0;
        fprintf(stderr, "make: *** No targets specified and no makefile found.  Stop.\n");
        return 2;
    }
    if (first_target && (!strcmp(first_target, "clean") || !strcmp(first_target, "distclean"))) {
        // Monocs は Makefile のコマンドを動かさないので、clean は「作った実行ファイルと、選んだ作り方を消す」
        if (mi.target[0]) {
            char *prog = path_in(dir, mi.target);
            if (prog && is_executable(prog) && remove(prog) == 0)
                printf("rm -f %s\n", mi.target);
            free(prog);
        }
        make_free(&mi);
        remove(args_path);
        remove(plan_path);
        return 0;
    }
    make_free(&mi);
    // 前の .monocs-make（うまくいかなければ戻す）
    char *old = nullptr;
    FILE *f = fopen(args_path, "r");
    if (f) {
        char buf[1024];
        size_t k = fread(buf, 1, sizeof buf - 1, f);
        buf[k] = '\0';
        old = strdup(buf);
        fclose(f);
    }
    if (line[0]) {
        f = fopen(args_path, "w");
        if (f) {
            fprintf(f, "%s\n", line);
            fclose(f);
        }
    } else {
        remove(args_path);
    }
    make_read(dir, &mi);
    bool ok = mi.target[0] != '\0';
    char target[256];
    snprintf(target, sizeof target, "%s", mi.target);
    if (!ok) {
        make_free(&mi);
        restore_args(args_path, old);
        if (first_target && !strchr(line, '=')) {
            // Makefile にその目標の規則がなければ、暗黙の規則（NAME.c）。GNU make と同じ
            int r = build_implicit(dir, first_target);
            if (r >= 0)
                return r;
        }
        if (first_target)
            fprintf(stderr, "make: *** No rule to make target '%s'.  Stop.\n", first_target);
        else
            fprintf(stderr, "make: *** no program found in the Makefile (Monocs reads the Makefile; it does not run its commands).  Stop.\n");
        return 2;
    }
    if (!make_write_plan(dir, &mi)) {
        fprintf(stderr, "make: %s: %s\n", plan_path, strerror(errno));
        make_free(&mi);
        restore_args(args_path, old);
        return 2;
    }
    // 前に make が作った実行ファイル（2026-11-17〜19 の形）が残っていれば消す（./prog でソースより先に動いてしまう）
    char *out = path_in(dir, target);
    if (out && is_executable(out))
        remove(out);
    free(out);
    int r = build(target, dir, mi.nsrcs);
    make_free(&mi);
    if (r) {
        restore_args(args_path, old);   // うまくいかなかった選び方は覚えない（.monocs-plan は次に使うときに書き直される）
        return r;
    }
    free(old);
    return 0;
}
