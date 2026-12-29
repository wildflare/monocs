// 実行ファイル（cc -o が作る。つなぐ前のコンパイルの結果をまとめたもの）を書く・読む

#define _DEFAULT_SOURCE     // open_memstream・fmemopen（実行ファイルの読み書き）
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include "run.h"
#include "../libc/heap.h"
#include "../kernel/smp.h"
#include "run_int.h"

// ---- 実行ファイル（2026-11-17。Linux と同じく make・cc -o で作り、./run_prog で動かす） ----
// 形（リトルエンディアン）: "MONOCSX\0"、u32 版、u32 オブジェクトの数、各: u64 大きさと slimcc_obj_save の中身。
// 中はつなぐ前のコンパイルの結果（OS の関数は名前のまま）で、動かすたびに OS の関数とつなぐ。なので、
// カーネルを入れ替えても作り直さずに動く（Linux の実行ファイルが、新しいカーネルでも動くのと同じ）
#define EXE_MAGIC   "MONOCSX"   // 8 バイト（終わりの \0 も）。2026-11-21 までは "UNUXEXE"、その後 "HIBANAX"（作り直す）
#define EXE_VERSION 1

bool slimcc_is_executable(const char *path)
{
    struct stat st;
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode))
        return false;   // フォルダ・ないもの（フォルダを fopen しない）
    FILE *f = fopen(path, "rb");
    if (!f)
        return false;
    char m[8];
    bool ok = fread(m, 1, 8, f) == 8 && !memcmp(m, EXE_MAGIC, 8);
    fclose(f);
    return ok;
}

static bool write_executable(const char *out, SlimccObj **objs, int n)
{
    char tmp[1024];
    snprintf(tmp, sizeof tmp, "%s.tmp", out);
    FILE *f = fopen(tmp, "wb");
    if (!f) {
        fprintf(stderr, "%s: cannot create\n", out);
        return false;
    }
    uint32_t ver = EXE_VERSION, cnt = (uint32_t)n;
    bool ok = fwrite(EXE_MAGIC, 1, 8, f) == 8 && fwrite(&ver, 4, 1, f) == 1 && fwrite(&cnt, 4, 1, f) == 1;
    for (int i = 0; ok && i < n; i++) {
        char *buf = nullptr;
        size_t len = 0;
        FILE *m = open_memstream(&buf, &len);
        ok = m && slimcc_obj_save(objs[i], m);
        if (m)
            fclose(m);
        uint64_t len64 = len;
        ok = ok && fwrite(&len64, 8, 1, f) == 1 && fwrite(buf, 1, len, f) == len;
        free(buf);
    }
    ok = !fclose(f) && ok;
    if (!ok || rename(tmp, out) != 0) {
        remove(tmp);
        fprintf(stderr, "%s: cannot write\n", out);
        return false;
    }
    return true;
}

// 実行ファイルの中のオブジェクトを読み解く仕事（使えるコアで分担する。Lua の 33 個を 1 つのコアで読むと、
// ソースからキャッシュで動かすより遅かった）
typedef struct {
    const char *buf;
    const uint64_t *off, *len;
    SlimccObj **objs;
    int n;
    _Atomic int next;
    _Atomic bool failed;
} ExeJob;

static void exe_worker(void *arg)
{
    ExeJob *j = arg;
    malloc_kernel_begin();      // コア 0 と同じくカーネル用のヒープから（compile_worker と同じ）
    for (int i; (i = atomic_fetch_add(&j->next, 1)) < j->n;) {
        j->objs[i] = slimcc_obj_load_mem(j->buf + j->off[i], j->len[i]);
        if (!j->objs[i])
            atomic_store(&j->failed, true);
    }
    malloc_kernel_end();
}

static char *read_whole(const char *path, size_t *len)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return nullptr;
    char *buf = nullptr;
    long size;
    if (!fseek(f, 0, SEEK_END) && (size = ftell(f)) >= 0 && !fseek(f, 0, SEEK_SET) && (buf = malloc((size_t)size + 1)) &&
        fread(buf, 1, (size_t)size, f) != (size_t)size) {
        free(buf);
        buf = nullptr;
    }
    if (buf)
        *len = (size_t)size;
    fclose(f);
    return buf;
}

static SlimccImage *load_once(const char *path, bool service, bool *again)
{
    size_t size = 0;
    char *buf = read_whole(path, &size);
    if (!buf)
        return nullptr;
    uint32_t ver, cnt;
    if (size < 16 || memcmp(buf, EXE_MAGIC, 8) || (memcpy(&ver, buf + 8, 4), memcpy(&cnt, buf + 12, 4), ver != EXE_VERSION) ||
        cnt == 0 || cnt > 4096) {
        fprintf(stderr, "%s: not a Monocs executable of this version (make it again)\n", path);
        free(buf);
        return nullptr;
    }
    uint64_t *off = calloc(cnt, sizeof *off), *len = calloc(cnt, sizeof *len);
    SlimccObj **objs = calloc(cnt, sizeof *objs);
    bool ok = off && len && objs;
    size_t p = 16;
    for (uint32_t i = 0; ok && i < cnt; i++) {
        uint64_t l;
        if (p + 8 > size)
            ok = false;
        else {
            memcpy(&l, buf + p, 8);
            p += 8;
            ok = l <= size - p;
            off[i] = p;
            len[i] = l;
            p += l;
        }
    }
    SlimccImage *img = nullptr;
    if (ok) {
        ExeJob job = {.buf = buf, .off = off, .len = len, .objs = objs, .n = (int)cnt};
        bool started[SMP_MAX_CORES] = {};
        for (int c = 1; c < smp_cores() && c < (int)cnt; c++)
            started[c] = smp_run(c, exe_worker, &job);
        exe_worker(&job);
        for (int c = 1; c < SMP_MAX_CORES; c++)
            if (started[c] && !smp_wait(c))
                atomic_store(&job.failed, true);
        ok = !atomic_load(&job.failed);
        if (ok)
            img = run_link_objs(objs, (int)cnt, service, EXEC_KEEP, again);
    }
    if (!ok)
        fprintf(stderr, "%s: broken executable\n", path);
    if (objs)
        run_free_objs(objs, (int)cnt);
    free(off);
    free(len);
    free(buf);
    return img;
}

SlimccImage *load_executable(const char *path, bool service)
{
    bool again = false;
    SlimccImage *img = load_once(path, service, &again);
    return again && run_link_again() ? load_once(path, service, nullptr) : img;
}

// cc -o OUT FILE.c...（gcc と同じ書き方）: いくつかの .c を、flags（-D・-U・-I・-std=・-l名前 など）でコンパイルして
// 1 つの実行ファイルにする
bool slimcc_make_executable_files(const char *const *files, int nfiles, const char *const *flags, const char *out)
{
    for (int i = 0; i < nfiles; i++) {
        struct stat st;
        if (stat(files[i], &st) == 0 && S_ISDIR(st.st_mode)) {
            fprintf(stderr, "cc: %s: is a directory (name its .c files, or use run or make for a folder)\n", files[i]);
            return false;
        }
    }
    Flags f;
    init_flags(&f);
    add_flags(&f, flags, "cc");
    Sources s = {0};
    LibSet ls = {0};
    bool ok = true;
    for (int i = 0; ok && i < nfiles; i++)
        ok = run_add_source(&s, files[i], &f);
    ok = ok && run_add_libraries(&s, &ls, &f);
    SlimccObj **objs = nullptr;
    int n = s.n;
    if (ok && n) {
        objs = run_compile_many(&s, false);
    }
    run_free_sources(&s);
    run_free_libs(&ls);
    if (!objs)
        return false;
    SlimccImage *img = run_link_objs(objs, n, false, EXEC_KEEP, nullptr);
    // サービス（svc start）は main の代わりに service_poll を持つ
    bool entry = img && (slimcc_symbol(img, "main") || slimcc_symbol(img, "service_poll"));
    if (img && !entry)
        fprintf(stderr, "link error: undefined symbol 'main'\n");
    ok = entry && write_executable(out, objs, n);
    if (img)
        slimcc_free_image(img);
    run_free_objs(objs, n);
    return ok;
}
