// コンパイラが途中で落ちた（例外で抜けた）後も、次のコンパイルが正しいか（libslimcc。2026-12-23）
//   slimcc-abort [-g] [-n 回数] A.c B.c   （A.c のコンパイルを、いろいろな所で longjmp で抜けてから、B.c が最初と同じ結果か）
//   slimcc-abort -oom …         longjmp の代わりに、そこから先のヒープの確保をすべて失敗させる（落ちずに out of memory の
//                               誤りになるか。欠けた結果を成功として返さないか。2026-12-29）
//   slimcc-abort -oom1 …        1 回だけ失敗させる。SLIMCC_THREADS=N（手分け）なら、残りを作り直して正しい結果になることが多い
//                               （その回数を出す。2027-01-01）
// 抜ける所は、メモリの確保・アセンブリの出力・式のコード生成（ld の --wrap で数える）。コンパイル全体に均等に散らす。
#define _GNU_SOURCE
#include "../libslimcc.h"
#include "par_threads.h"
#include <setjmp.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern _Thread_local char *argv0;
static jmp_buf out;
static _Atomic long count;
static long stop_at;            // 0 なら抜けない
static bool debug_vars;
static bool oom, once;          // -oom・-oom1
static _Atomic bool dry;        // この間は確保がすべて失敗する

static void tick(void)
{
    if (!oom && ++count == stop_at)
        longjmp(out, 1);
}

void *__real_zone_malloc(size_t n);
void *__real_zone_calloc(size_t n, size_t sz);
void *__real_zone_realloc(void *p, size_t n);
int __real_slimcc_vformat(char *buf, size_t size, const char *fmt, va_list ap, bool *ok);
void *__wrap_zone_malloc(size_t n) { tick(); return __real_zone_malloc(n); }
void *__wrap_zone_calloc(size_t n, size_t sz) { tick(); return __real_zone_calloc(n, sz); }
void *__wrap_zone_realloc(void *p, size_t n) { tick(); return __real_zone_realloc(p, n); }
int __wrap_slimcc_vformat(char *buf, size_t size, const char *fmt, va_list ap, bool *ok)
{
    tick();
    return __real_slimcc_vformat(buf, size, fmt, ap, ok);
}

// 今までのコード生成（下見の間は出力も確保もほとんどしないので、ここでも抜ける）
void __real_gen_expr(void *node);
void __real_gen_addr(void *node);
void __wrap_gen_expr(void *node) { tick(); __real_gen_expr(node); }
void __wrap_gen_addr(void *node) { tick(); __real_gen_addr(node); }

void *__real_malloc(size_t n);
void *__real_calloc(size_t n, size_t sz);
void *__real_realloc(void *p, size_t n);
static bool fails(void)
{
    if (!oom || ++count != stop_at)
        return dry;
    dry = !once;
    return true;
}
void *__wrap_malloc(size_t n) { return fails() ? NULL : __real_malloc(n); }
void *__wrap_calloc(size_t n, size_t sz) { return fails() ? NULL : __real_calloc(n, sz); }
void *__wrap_realloc(void *p, size_t n) { return fails() ? NULL : __real_realloc(p, n); }

static char *compile(const char *path, size_t *len)     // 結果の中身（slimcc_obj_save の形）
{
    static const char *const dirs[] = {"../os/api/include", NULL};
    SlimccOptions opt = {.openmp = true, .debug_vars = debug_vars, .include_paths = dirs};
    SlimccObj *obj = slimcc_compile(path, NULL, &opt);
    if (!obj)
        return NULL;
    char *buf;
    FILE *f = open_memstream(&buf, len);
    bool ok = slimcc_obj_save(obj, f) && !ferror(f);
    ok &= !fclose(f);
    slimcc_free_obj(obj);
    if (!ok) {
        free(buf);
        return NULL;
    }
    return buf;
}

int main(int argc, char **argv)
{
    argv0 = argv[0];
    static int n = 400, i, nbad, nok;             // static: longjmp の後も値が残る
    for (; argc > 3; argc--, argv++) {
        if (!strcmp(argv[1], "-g")) {       // 今までのコード生成だけで（下見の途中でも抜ける）
            debug_vars = true;
        } else if (!strcmp(argv[1], "-oom")) {
            oom = true;
        } else if (!strcmp(argv[1], "-oom1")) {
            oom = once = true;
        } else if (!strcmp(argv[1], "-n")) {
            n = atoi(argv[2]);
            argc--, argv++;
        }
    }
    if (argc != 3)
        return 2;
    static size_t want_len, len;
    static char *want, *got;
    static long total;
    want = compile(argv[2], &want_len);
    count = 0;
    static char *full;                      // A.c の正しい結果
    static size_t full_len;
    full = compile(argv[1], &full_len);
    total = count;
    if (!want || !total)
        return 2;
    for (i = 0; i < n; i++) {
        long at = total * (2L * i + 1) / (2L * n) + 1;
        count = 0;
        stop_at = at;
        if (!setjmp(out))
            got = compile(argv[1], &len);
        dry = false;
        stop_at = 0;
        if (oom && got && (len != full_len || memcmp(got, full, len)) && nbad++ < 5)
            printf("no memory at %ld of %ld: a wrong object\n", at, total);
        nok += oom && got;
        if (oom)
            free(got);
        got = compile(argv[2], &len);
        if (!got || len != want_len || memcmp(got, want, len)) {
            if (nbad++ < 5)
                printf("stopped at %ld of %ld: the next compile %s\n", total * (2L * i + 1) / (2L * n) + 1, total,
                       got ? "differs" : "fails");
        }
        free(got);
    }
    if (once)
        printf("recovered %d\n", nok);
    printf("%d of %d bad\n", nbad, n);
    return nbad != 0;
}
