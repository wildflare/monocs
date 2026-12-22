// コンパイルするファイルを集める: フォルダの .c・.runignore・Makefile の計画・-l名前 のライブラリ

#define _DEFAULT_SOURCE     // open_memstream・fmemopen（実行ファイルの読み書き）
#include <stdlib.h>
#include <string.h>
#include <dirent.h>
#include <fnmatch.h>
#include <sys/stat.h>
#include "run_int.h"

bool run_add_source(Sources *s, const char *path, const Flags *f)
{
    if (s->n == s->cap) {
        int cap = s->cap ? s->cap * 2 : 32;
        char **p = realloc(s->names, sizeof(char *) * (size_t)cap);
        if (!p)
            return false;
        s->names = p;
        const Flags **q = realloc(s->flags, sizeof(Flags *) * (size_t)cap);
        if (!q)
            return false;
        s->flags = q;
        s->cap = cap;
    }
    s->flags[s->n] = f;
    size_t len = strlen(path) + 1;
    if (!(s->names[s->n] = malloc(len)))
        return false;
    memcpy(s->names[s->n++], path, len);
    return true;
}

void run_free_sources(Sources *s)
{
    for (int i = 0; i < s->n; i++)
        free(s->names[i]);
    free(s->names);
    free(s->flags);
    *s = (Sources){0};
}

// 除くもの（アプリ・ライブラリのフォルダの .runignore。.gitignore と同じ考え方）: 1 行に 1 つのパターン
// （# で始まる行と空の行は飛ばす。* ? [] が使える。fnmatch）。/ を含まないもの（test_buffer.c、*_test.c）は
// どのフォルダの中でも名前で比べ、/ を含むもの（tests/、tools/*.c）はフォルダからの位置で比べる。
// 終わりが / ならフォルダだけ。compile_flags.txt に書かないのは、clangd がその行をすべてオプションとして読むため
// 行の数は決めない（2026-12-04。前は 64 行までで、それより後ろを黙って捨てていた。nano の gnulib は 103 行）
typedef struct {
    char (*pats)[128];
    bool *dir_only;
    int n, cap;
} Ignore;

static void load_ignore(const char *root, Ignore *ig)
{
    *ig = (Ignore){0};
    char path[512];
    snprintf(path, sizeof(path), "%s/.runignore", root);
    FILE *fp = fopen(path, "r");
    if (!fp)
        return;
    char line[160];
    while (fgets(line, sizeof(line), fp)) {
        line[strcspn(line, "\r\n")] = '\0';
        char *p = line;
        while (*p == ' ' || *p == '\t')
            p++;
        size_t len = strlen(p);
        while (len && (p[len - 1] == ' ' || p[len - 1] == '\t'))
            p[--len] = '\0';
        if (!len || p[0] == '#')
            continue;
        bool dir_only = p[len - 1] == '/';
        if (dir_only)
            p[--len] = '\0';
        if (p[0] == '/')    // 先頭の / は「このフォルダから」（.gitignore と同じ）
            p++;
        if (!*p)
            continue;
        if (ig->n == ig->cap) {
            int cap = ig->cap ? ig->cap * 2 : 32;
            char (*np)[128] = realloc(ig->pats, (size_t)cap * sizeof(ig->pats[0]));
            bool *nd = np ? realloc(ig->dir_only, (size_t)cap * sizeof(bool)) : nullptr;
            if (np)
                ig->pats = np;
            if (!nd)
                break;
            ig->dir_only = nd;
            ig->cap = cap;
        }
        snprintf(ig->pats[ig->n], sizeof(ig->pats[0]), "%s", p);
        ig->dir_only[ig->n++] = dir_only;
    }
    fclose(fp);
}

// rel（フォルダからの位置）を除くか
static bool ignored(const Ignore *ig, const char *rel, bool is_dir)
{
    const char *base = strrchr(rel, '/');
    base = base ? base + 1 : rel;
    for (int i = 0; i < ig->n; i++) {
        if (ig->dir_only[i] && !is_dir)
            continue;
        const char *pat = ig->pats[i];
        bool match = strchr(pat, '/') ? fnmatch(pat, rel, FNM_PATHNAME) == 0 : fnmatch(pat, base, 0) == 0;
        if (match)
            return true;
    }
    return false;
}

// dir の中（サブフォルダも）の .c を足す。「.」で始まるもの（隠しファイル・.cache など）と、.runignore に
// 書いたものは飛ばす。root は .runignore を読んだフォルダ。足したものは、この呼び出しの分だけ名前の順に
// 並べる（どのコアが何をコンパイルしても、つなぐ順は同じ）
static bool add_directory_in(Sources *s, const char *root, const Ignore *ig, const char *dir, const Flags *f,
                             int depth)
{
    DIR *d = opendir(dir);
    if (!d) {
        fprintf(stderr, "%s: cannot open\n", dir);
        return false;
    }
    int first = s->n;
    bool ok = true;
    struct dirent *e;
    char sub[512];
    while (ok && (e = readdir(d))) {
        size_t len = strlen(e->d_name);
        if (e->d_name[0] == '.')
            continue;
        snprintf(sub, sizeof(sub), "%s%s%s", dir, dir[strlen(dir) - 1] == '/' ? "" : "/", e->d_name);
        size_t rlen = strlen(root);
        const char *rel = sub + rlen + (root[rlen - 1] == '/' ? 0 : 1);
        bool is_dir = e->d_type == DT_DIR;
        if (ignored(ig, rel, is_dir))
            continue;
        if (is_dir) {
            if (depth < 8)      // 深すぎるもの（輪になったリンクはないが念のため）は探さない
                ok = add_directory_in(s, root, ig, sub, f, depth + 1);
        } else if (len >= 3 && !strcmp(e->d_name + len - 2, ".c")) {
            ok = run_add_source(s, sub, f);
        }
    }
    closedir(d);
    qsort(s->names + first, (size_t)(s->n - first), sizeof(char *), run_compare_names);
    return ok;
}

// アプリ・ライブラリのフォルダ root の .c を足す（root の .runignore を使う）
static bool add_directory(Sources *s, const char *root, const Flags *f)
{
    Ignore ig;
    load_ignore(root, &ig);
    bool ok = add_directory_in(s, root, &ig, root, f, 0);
    free(ig.pats);
    free(ig.dir_only);
    return ok;
}

// オプションを f に読み（extra はその後に足す。-std= は後のものが勝つ）、.c を s に足す。
// オプションの文字列は c が持つ（コンパイルが終わるまで run_free_folder しない）
bool run_load_folder(Sources *s, const char *dir, Flags *f, FolderConf *c, const char *const *extra)
{
    *c = (FolderConf){0};
    if (plan_read(dir, &c->mk)) {
        if (c->mk.nsrcs)
            c->make = true;
        else
            plan_free(&c->mk);  // プログラムを作る規則がない: 前と同じく、フォルダの .c を使う
    }
    if (c->make) {
        for (int i = 0; i < c->mk.nflags; i++)
            add_flag(f, c->mk.flags[i]);
    } else {
        c->keep = read_compile_flags(dir, f);
    }
    add_flags(f, extra, "run");
    if (!c->make)
        return add_directory(s, dir, f);
    for (int i = 0; i < c->mk.nsrcs; i++)
        if (!run_add_source(s, c->mk.srcs[i], f))
            return false;
    return true;
}

void run_free_folder(FolderConf *c)
{
    plan_free(&c->mk);
    free(c->keep);
    *c = (FolderConf){0};
}

void run_free_libs(LibSet *ls)
{
    for (int i = 0; i < ls->n; i++) {
        run_free_folder(&ls->libs[i].conf);
        free(ls->libs[i].f);
    }
    ls->n = 0;
}

static bool add_library(Sources *s, LibSet *ls, const char *name, int depth)
{
    for (int i = 0; i < ls->n; i++)
        if (!strcmp(ls->libs[i].name, name))
            return true;    // もうつないだ（輪になった指定でも止まる）
    char dir[300];
    snprintf(dir, sizeof(dir), "%s/%s", LIB_DIR, name);
    struct stat st;
    if (stat(dir, &st) != 0 || !S_ISDIR(st.st_mode)) {
        fprintf(stderr, "-l%s: %s がありません\n", name, dir);
        return false;
    }
    if (ls->n == MAX_LIBS || depth > 8) {
        fprintf(stderr, "-l%s: ライブラリが多すぎます\n", name);
        return false;
    }
    Flags *f = malloc(sizeof(Flags));
    if (!f)
        return false;
    init_flags(f);
    Lib *lib = &ls->libs[ls->n++];
    snprintf(lib->name, sizeof(lib->name), "%s", name);
    lib->f = f;
    // 自分のヘッダーを <名前.h> でも探せるように、自分のフォルダを -I に（キャッシュのキーにも入る）
    snprintf(f->self_inc, sizeof(f->self_inc), "-I%s", dir);
    add_flag(f, f->self_inc);
    int before = s->n;
    if (!run_load_folder(s, dir, f, &lib->conf, nullptr))
        return false;
    if (s->n == before) {
        fprintf(stderr, "%s: no .c files\n", dir);
        return false;
    }
    // このライブラリが使うライブラリ（-l は add_flag が f->libs に入れ、-I も足してある）
    for (int i = 0; i < f->nlib; i++)
        if (!add_library(s, ls, f->libs[i] + strlen(LIB_DIR) + 1, depth + 1))
            return false;
    return true;
}

// アプリがつなぐライブラリ（-l）の .c を足す
bool run_add_libraries(Sources *s, LibSet *ls, const Flags *f)
{
    for (int i = 0; i < f->nlib; i++)
        if (!add_library(s, ls, f->libs[i] + strlen(LIB_DIR) + 1, 0))
            return false;
    return true;
}
