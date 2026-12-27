// コンパイルのオプション: アプリにいつも渡す定義、run のオプションと compile_flags.txt の読み方、キャッシュの鍵

#define _DEFAULT_SOURCE     // open_memstream・fmemopen（実行ファイルの読み書き）
#include <stdlib.h>
#include <string.h>
#include "../kernel/fnv.h"
#include "run_int.h"

static const char *const app_defines[] = {"_POSIX_MONOTONIC_CLOCK=200112L", "_POSIX_THREADS=200809L",
                                          "_POSIX_PRIORITY_SCHEDULING=200809L",
                                          "_SC_NPROCESSORS_CONF=1000", "_SC_NPROCESSORS_ONLN=1001",
                                          "_SC_PHYS_PAGES=1002", "_SC_AVPHYS_PAGES=1003",
                                          // tmpnam の名前の大きさと置き場所（Linux の glibc と同じ。picolibc は 8 と ""。
                                          // 2026-11-16。os/libc/popen.c の tmpnam・tmpfile）
                                          "__L_tmpnam=20", "__P_tmpdir=\"/tmp\"",
                                          // POSIX の _setjmp・_longjmp（シグナルのマスクを保存しない版。Monocs の
                                          // setjmp はもともと保存しないので同じ。picolibc にない。Lua の LUA_USE_POSIX）
                                          "_setjmp=setjmp", "_longjmp=longjmp",
                                          // select の fd_set の大きさ（Linux の glibc と同じ 1024。picolibc は 64 で、
                                          // fd は 255 まで使える。カーネルの select は n ビットだけを読み書きする。
                                          // os/libc/select.c。2026-11-21）
                                          "FD_SETSIZE=1024", nullptr};

// キャッシュのキーに足す。入りきらなければ、終わりの 17 文字を全部のハッシュにする（前は黙って切れ、オプションの
// 違うコンパイルが同じキーになりえた。2026-11-20）
static void key_add(Flags *f, const char *a)
{
    if (!f->key_hash)
        f->key_hash = FNV_OFFSET;
    for (const char *p = a;; p++) {
        f->key_hash = (f->key_hash ^ (uint8_t)(*p ? *p : 0x1f)) * FNV_PRIME;
        if (!*p)
            break;
    }
    size_t k = strlen(f->key);
    if (!f->key_full && k + strlen(a) + 2 <= sizeof(f->key)) {
        snprintf(f->key + k, sizeof(f->key) - k, "%s\x1f", a);
        return;
    }
    f->key_full = true;
    snprintf(f->key + sizeof(f->key) - 18, 18, "#%016llx", (unsigned long long)f->key_hash);
}

static void flag_overflow(Flags *f, const char *a, int max)
{
    if (!f->too_many)
        fprintf(stderr, "run: too many %.2s options (up to %d in all); not compiling\n", a, max);
    f->too_many = true;
}

bool add_flag(Flags *f, const char *a)
{
    // キャッシュのキーにも入れる（順も含めて同じオプションなら同じキー）
    key_add(f, a);
    if (f->want_include) {
        f->want_include = false;
        if (f->nforced < MAX_FLAGS)
            f->forced[f->nforced++] = a;
        else
            flag_overflow(f, a, MAX_FLAGS);
    } else if (!strcmp(a, "-include"))
        f->want_include = true;     // GCC と同じく、次の語がファイル
    else if (!strncmp(a, "-std=", 5))
        f->opt.std = a + 5;
    else if (!strncmp(a, "-D", 2) && a[2]) {
        if (f->ndef < MAX_FLAGS)
            f->defines[f->ndef++] = a + 2;
        else
            flag_overflow(f, a, MAX_FLAGS);
    } else if (!strncmp(a, "-U", 2) && a[2]) {
        if (f->nundef < MAX_FLAGS)
            f->undefines[f->nundef++] = a + 2;
        else
            flag_overflow(f, a, MAX_FLAGS);
    }
    else if (!strcmp(a, "-g") || !strcmp(a, "-d"))   // -d: run -d のデバッガー（os/arch/aarch64/debug.c）
        f->opt.debug_vars = true;   // 最適化せず、落ちたときに局所変数の値を出す（cc/gen_debug.c の emit_var_table。2026-12-03）
    else if (!strcmp(a, "-fopenmp"))
        f->opt.openmp = true;   // #pragma omp（cc/omp*.c。ランタイムは os/libc/omp.c）
    else if (!strcmp(a, "-fno-schedule-insns2") || !strcmp(a, "-fschedule-insns2"))
        f->opt.no_schedule = a[2] == 'n';   // 命令の並べ替え（cc/sched_*.c。既定でする）
    else if (!strcmp(a, "-fno-unroll-loops") || !strcmp(a, "-funroll-loops"))
        f->opt.no_unroll = a[2] == 'n';     // ループの展開（cc/ir_*.c。既定でする）
    else if (!strcmp(a, "-fno-tree-vectorize") || !strcmp(a, "-ftree-vectorize"))
        f->opt.no_vectorize = a[2] == 'n';  // ループのベクトル化（cc/ir_vec.c。既定でする）
    else if (!strcmp(a, "-fno-strict-aliasing") || !strcmp(a, "-fstrict-aliasing"))
        f->opt.no_strict_aliasing = a[2] == 'n';  // 型による別名の判定（cc/ir_*.c。既定でする）
    else if (!strncmp(a, "-I", 2) && a[2]) {
        if (f->ninc < MAX_FLAGS)
            f->includes[f->ninc++] = a + 2;
        else
            flag_overflow(f, a, MAX_FLAGS);
    } else if (!strncmp(a, "-l", 2) && a[2] && !strchr(a + 2, '/') && f->nlib >= MAX_LIBS) {
        flag_overflow(f, a, MAX_LIBS);
    } else if (!strncmp(a, "-l", 2) && a[2] && !strchr(a + 2, '/')) {
        // /lib/名前 の .c を一緒にコンパイルし、そのヘッダーも探せるようにする
        snprintf(f->libs[f->nlib], sizeof(f->libs[0]), "%s/%s", LIB_DIR, a + 2);
        snprintf(f->lib_inc[f->nlib], sizeof(f->lib_inc[0]), "%s", f->libs[f->nlib]);
        if (f->ninc < MAX_FLAGS + MAX_LIBS)
            f->includes[f->ninc++] = f->lib_inc[f->nlib];
        f->nlib++;
    } else
        return false;
    return true;
}

void init_flags(Flags *f)
{
    *f = (Flags){.opt = {.std = "gnu23", .line_info = true,   // 行の表（落ちたときの「ファイル:行」。2026-12-03）
                        // カーネルもアプリも同じ RAM（512MB）の中なので、ほかのファイル・OS の変数も直接読む（2026-12-27。前は
                        // GOT から番地を読んでいて、DOOM の計算が 6% 遅かった）
                        .near_externs = true}};
    for (int i = 0; app_defines[i]; i++) {
        f->defines[f->ndef++] = app_defines[i];
        key_add(f, app_defines[i]);
    }
    f->opt.defines = f->defines;
    f->opt.undefines = f->undefines;
    f->opt.include_paths = f->includes;
    f->opt.forced_includes = f->forced;
}

void add_flags(Flags *f, const char *const *flags, const char *from)
{
    for (int i = 0; flags && flags[i]; i++)
        if (!add_flag(f, flags[i]))
            fprintf(stderr, "%s: unknown option %s (ignored)\n", from, flags[i]);
}

// ディレクトリの compile_flags.txt（1 行に 1 つのオプション。clangd と同じ）を読む。返すのは読んだ文字列の塊
// （オプションが指すので、コンパイルが終わるまで解放しない）。-I の相対パスはディレクトリから
char *read_compile_flags(const char *dir, Flags *f)
{
    char path[512];
    snprintf(path, sizeof(path), "%s/compile_flags.txt", dir);
    FILE *fp = fopen(path, "r");
    if (!fp)
        return nullptr;
    size_t cap = 4096, len = 0;
    char *buf = malloc(cap);
    char line[512];
    while (buf && fgets(line, sizeof(line), fp)) {
        line[strcspn(line, "\r\n")] = '\0';
        if (!line[0] || line[0] == '#')
            continue;
        char tmp[600];
        if (!strncmp(line, "-I", 2) && line[2] && line[2] != '/')
            snprintf(tmp, sizeof(tmp), "-I%s/%s", dir, line + 2);
        else
            snprintf(tmp, sizeof(tmp), "%s", line);
        size_t n = strlen(tmp) + 1;
        if (len + n > cap)
            break;
        memcpy(buf + len, tmp, n);
        len += n;
    }
    fclose(fp);
    for (size_t p = 0; buf && p < len; p += strlen(buf + p) + 1)
        if (!add_flag(f, buf + p))
            fprintf(stderr, "%s: unknown option %s (ignored)\n", path, buf + p);
    return buf;
}
