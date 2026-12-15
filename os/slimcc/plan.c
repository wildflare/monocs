// フォルダの .monocs-plan を読む（2026-12-15。docs/simplify.md の A2）。
// Makefile を読むのは /usr/bin/make（bin/make/makefile.c）で、その結果（プログラムの名前・オプション・.c）と、読んだもの
// （ファイルの中身のハッシュ、あるかどうか、フォルダの名前の並び、環境変数）を .monocs-plan に書く。カーネルは読んだものが
// 今も同じかを確かめて（plan_fresh）、結果を使うだけ。形（1 行に 1 つ、タブで区切る）:
//   monocs-plan 1
//   f PATH 大きさ ハッシュ | f PATH -      ファイルの中身（- はなかった）
//   e PATH 0|1|2                          あるか（0 ない、1 ファイル、2 フォルダ）
//   d PATH ハッシュ | d PATH -             フォルダの名前の並び（readdir の順）
//   v NAME =値 | v NAME -                  環境変数
//   target NAME / flag OPT / src PATH / end
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include "plan.h"

void (*slimcc_plan_hook)(const char *path);

static char *sdup(const char *s)
{
    size_t n = strlen(s) + 1;
    char *d = malloc(n);
    if (d)
        memcpy(d, s, n);
    return d;
}

static char *path_in(const char *dir, const char *name)
{
    size_t n = strlen(dir) + strlen(name) + 2;
    char *p = malloc(n);
    if (p)
        snprintf(p, n, "%s%s%s", dir, strcmp(dir, "/") ? "/" : "", name);
    return p;
}

bool plan_has_makefile(const char *dir)
{
    static const char *const names[] = {"GNUmakefile", "makefile", "Makefile"};
    for (int i = 0; i < 3; i++) {
        char *p = path_in(dir, names[i]);
        struct stat st;
        bool ok = p && stat(p, &st) == 0 && !S_ISDIR(st.st_mode);
        free(p);
        if (ok)
            return true;
    }
    return false;
}

// FNV-1a（64 ビット）。bin/make/makefile.c と同じ
static unsigned long long fnv64(const void *p, size_t n, unsigned long long h)
{
    const unsigned char *c = p;
    for (size_t i = 0; i < n; i++)
        h = (h ^ c[i]) * 0x100000001b3ULL;
    return h;
}
#define FNV64_INIT 0xcbf29ce484222325ULL

static bool same_file(const char *path, const char *want)
{
    FILE *f = fopen(path, "r");
    if (!f)
        return !strcmp(want, "-");
    unsigned long long h = FNV64_INIT;
    size_t total = 0, n;
    char buf[4096];
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) {
        h = fnv64(buf, n, h);
        total += n;
    }
    fclose(f);
    char v[48];
    snprintf(v, sizeof v, "%zu %016llx", total, h);
    return !strcmp(v, want);
}

static bool same_dir(const char *path, const char *want)
{
    DIR *d = opendir(path);
    if (!d)
        return !strcmp(want, "-");
    unsigned long long h = FNV64_INIT;
    struct dirent *e;
    while ((e = readdir(d)))
        h = fnv64("\n", 1, fnv64(e->d_name, strlen(e->d_name), h));
    closedir(d);
    char v[24];
    snprintf(v, sizeof v, "%016llx", h);
    return !strcmp(v, want);
}

static bool same_entry(char kind, const char *key, const char *val)
{
    struct stat st;
    switch (kind) {
    case 'f':
        return same_file(key, val);
    case 'e':
        return !strcmp(val, stat(key, &st) ? "0" : S_ISDIR(st.st_mode) ? "2" : "1");
    case 'd':
        return same_dir(key, val);
    case 'v': {
        const char *v = getenv(key);
        return v ? val[0] == '=' && !strcmp(val + 1, v) : !strcmp(val, "-");
    }
    }
    return false;
}

static char *read_plan(const char *dir)
{
    char *p = path_in(dir, MAKE_PLAN_FILE);
    FILE *f = p ? fopen(p, "r") : nullptr;
    free(p);
    if (!f)
        return nullptr;
    size_t cap = 4096, len = 0, n;
    char *text = malloc(cap);
    while (text && (n = fread(text + len, 1, cap - len - 1, f)) > 0) {
        len += n;
        if (len + 1 == cap) {
            char *t = realloc(text, cap *= 2);
            if (!t)
                free(text);
            text = t;
        }
    }
    fclose(f);
    if (text)
        text[len] = '\0';
    return text;
}

// 1 行をタブで 3 つまでに分ける（書き換える）。分けた数
static int split(char *line, char **f)
{
    int n = 0;
    f[n++] = line;
    for (char *c = line; *c && n < 3; c++)
        if (*c == '\t') {
            *c = '\0';
            f[n++] = c + 1;
        }
    return n;
}

// 読んで調べる。fresh には「終わりの行まであって、読んだものがどれも同じ」か
static bool parse_plan(const char *dir, MakeInfo *mi, bool *fresh)
{
    *fresh = false;
    char *text = read_plan(dir);
    if (!text)
        return false;
    bool ok = !strncmp(text, "monocs-plan\t1\n", 14), same = true, ended = false;
    for (char *line = ok ? text + 14 : nullptr, *next; line && *line; line = next) {
        next = strchr(line, '\n');
        if (!next)
            break;      // 書きかけ（end の行がない）
        *next++ = '\0';
        char *f[3];
        int n = split(line, f);
        if (!strcmp(f[0], "end")) {
            ended = true;
            break;
        }
        if (n == 3 && strlen(f[0]) == 1) {
            if (same)
                same = same_entry(f[0][0], f[1], f[2]);
            continue;
        }
        if (n != 2)
            continue;
        if (!strcmp(f[0], "target")) {
            snprintf(mi->target, sizeof mi->target, "%s", f[1]);
        } else if (!strcmp(f[0], "flag") || !strcmp(f[0], "src")) {
            char ***list = f[0][0] == 'f' ? &mi->flags : &mi->srcs;
            int *cnt = f[0][0] == 'f' ? &mi->nflags : &mi->nsrcs;
            char **p = realloc(*list, sizeof **list * (size_t)(*cnt + 1));
            char *v = sdup(f[1]);
            if (p && v) {
                *list = p;
                p[(*cnt)++] = v;
            } else {
                if (p)
                    *list = p;
                free(v);
            }
        }
    }
    free(text);
    *fresh = ok && same && ended;
    return ok;
}

bool plan_fresh(const char *dir)
{
    MakeInfo mi = {0};
    bool fresh;
    bool ok = parse_plan(dir, &mi, &fresh);
    plan_free(&mi);
    return ok && fresh;
}

bool plan_read(const char *dir, MakeInfo *mi)
{
    *mi = (MakeInfo){0};
    if (!plan_has_makefile(dir))
        return false;
    bool fresh;
    if (!parse_plan(dir, mi, &fresh)) {
        plan_free(mi);
        fprintf(stderr, "%s: no " MAKE_PLAN_FILE "; run make there (the Makefile is read by /usr/bin/make)\n", dir);
    } else if (!fresh) {
        fprintf(stderr, "%s: " MAKE_PLAN_FILE " is older than the Makefile; run make there\n", dir);
    }
    return true;
}

void plan_free(MakeInfo *mi)
{
    for (int i = 0; i < mi->nflags; i++)
        free(mi->flags[i]);
    for (int i = 0; i < mi->nsrcs; i++)
        free(mi->srcs[i]);
    free(mi->flags);
    free(mi->srcs);
    *mi = (MakeInfo){0};
}

bool plan_program_name(const char *dir, char *name, size_t size)
{
    if (!plan_has_makefile(dir))
        return false;
    if (slimcc_plan_hook)
        slimcc_plan_hook(dir);
    MakeInfo mi = {0};
    bool fresh;
    bool ok = parse_plan(dir, &mi, &fresh) && mi.target[0];
    if (ok)
        snprintf(name, size, "%s", mi.target);
    plan_free(&mi);
    return ok;
}
