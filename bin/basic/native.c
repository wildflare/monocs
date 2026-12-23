// C に直したプログラム（comp.c）をコンパイルして動かす。動かしている間に呼ばれる関数もここ
//
// 初めはインタプリタで動かし、START 文を越えて動き続けたら C に直す（すぐ終わるプログラムは待たせない）。コンパイルは、
// 部分ごとに、HOT 回そこへ来てから。環境変数 BASIC_COMPILE: 0 なら直さない、1 なら初めから。BASIC_DUMP=ファイル で、
// コンパイルした C を書き出す
#include "comp.h"
#if __has_include(<monocs.h>)
#include <monocs.h>
#else
#include <dlfcn.h>
#include <unistd.h>
#endif

#define TICK 200                    // native_tick は、この数の文ごとに呼ばれる（exec.c の run）
#define START 20000
#define HOT   50

static int ticks;

// ---- コンパイル ----

#if __has_include(<monocs.h>)
static void load(Part *p)
{
    static const char *const flags[] = {"-std=c23", NULL};      // ISO の規格では a*b+c を 1 回の丸めにまとめない
    p->handle = monocs_cc_load("basic", p->text, flags);
    p->prog = monocs_cc_symbol(p->handle, "prog");
}

static void unload(void *handle) { monocs_cc_unload(handle); }
#else
static void load(Part *p)     // Linux で試すとき。BASIC_CC でコンパイラを選べる
{
    char dir[] = "/tmp/basicXXXXXX", cmd[600];
    if (!mkdtemp(dir))
        return;
    const char *cc = getenv("BASIC_CC");
    snprintf(cmd, sizeof(cmd), "%s/p.c", dir);
    FILE *f = fopen(cmd, "w");
    fputs(p->text, f);
    fclose(f);
    snprintf(cmd, sizeof(cmd), "%s -w -shared -fPIC -o %s/p.so %s/p.c -lm", cc ? cc : "gcc -O1 -std=c23 -ffp-contract=off", dir, dir);
    if (system(cmd) == 0) {
        snprintf(cmd, sizeof(cmd), "%s/p.so", dir);
        p->handle = dlopen(cmd, RTLD_NOW);
        p->prog = p->handle ? dlsym(p->handle, "prog") : NULL;
    }
    snprintf(cmd, sizeof(cmd), "rm -r %s", dir);
    system(cmd);
}

static void unload(void *handle) { dlclose(handle); }
#endif

static void build(Part *p)
{
    const char *dump = getenv("BASIC_DUMP");
    FILE *f = dump ? fopen(dump, "a") : NULL;
    if (f) {
        fputs(p->text, f);
        fclose(f);
    }
    load(p);
    p->failed = !p->prog;
    free(p->text);
    p->text = NULL;
}

static int mode(void)               // BASIC_COMPILE の値。なければ -1
{
    static int m = -2;
    if (m == -2) {
        const char *s = getenv("BASIC_COMPILE");
        m = s ? atoi(s) : -1;
    }
    return m;
}

static void start(void)
{
    translate();
    for (int i = 0; i < nentries; i++)
        entries[i].tok->entry = i + 1;
}

void native_start(void)
{
    if (mode() == 1 && !nparts)
        start();
}

void native_tick(void)
{
    if (!nparts && mode() && ++ticks > START / TICK)
        start();
}

void native_drop(void)
{
    for (int i = 0; i < nentries; i++)
        entries[i].tok->entry = 0;
    for (int i = 0; i < nparts; i++) {
        free(parts[i].text);
        if (parts[i].handle)
            unload(parts[i].handle);
    }
    free(parts);
    free(places);
    free(entries);
    parts = NULL;
    places = entries = NULL;
    nparts = nplaces = nentries = ticks = 0;
}

void native_run(void)
{
    if (memcmp(deftype, cdeftype, sizeof(cdeftype)))        // DEFINT などがまだ動いていない
        return;
    int r = -ip->entry;
    while (r < 0) {                 // 負なら、その番号の所（ほかの部分）へ
        Place *e = &entries[-r - 1];
        Part *p = &parts[part_of(e->line->idx)];
        if (!p->prog && !p->failed && (++p->heat > HOT || mode() == 1))
            build(p);
        if (!p->prog) {
            cur_line = e->line;
            ip = e->tok;
            return;
        }
        r = p->prog(-r);
    }
    cur_line = places[r].line;
    ip = places[r].tok;
}

// ---- 直した C が呼ぶ関数 ----

void rt_at(int id)                  // この後のエラーは、この文のもの
{
    cur_line = places[id].line;
    ip = stmt_ip = places[id].tok;
}

void rt_step(int id)
{
    rt_at(id);
    if (ntemps)
        str_sweep();
    exec_simple();
}

void rt_poll(int id)
{
    rt_at(id);
    poll_events();
}

void rt_error(int id, int code)
{
    rt_at(id);
    err(code);
}

int rt_for(double *var, int type, double from, double limit, double step, int body)
{
    *var = from;
    return for_begin((For){.var = var, .type = type, .limit = limit, .step = step, .line = places[body].line, .ip = places[body].tok});
}

static Value call(int op, int n, int types, const double *d, Str *const *s)
{
    Value a[3];
    for (int i = 0; i < n; i++) {
        int type = types >> i * 2 & 3;
        a[i] = type == VT_STR ? str(*s++) : num(*d++, type);
    }
    return builtin(op, a, n);
}

double rt_num(int op, int n, int types, double a, double b, double c, Str *s, Str *t)
{
    return call(op, n, types, (double[]){a, b, c}, (Str *[]){s, t}).d;
}

Str *rt_str(int op, int n, int types, double a, double b, double c, Str *s, Str *t)
{
    return call(op, n, types, (double[]){a, b, c}, (Str *[]){s, t}).s;
}

Str *rt_cat(const Str *a, const Str *b) { return str_cat(a, b); }
int rt_compare(const Str *a, const Str *b) { return str_compare(a, b); }
void rt_sweep(void) { str_sweep(); }

void rt_set(Str **var, Str *s)
{
    store((Ref){.type = VT_STR, .s = var}, str(s));
    str_sweep();
}

int rt_defined(Func **slot, const Tok *body) { return *slot && (*slot)->body == body; }
