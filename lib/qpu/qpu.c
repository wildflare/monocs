// GPU（VideoCore IV の QPU）で計算する（/usr/lib/qpu。monocs_qpu.h。2026-12-04）。
// 電源と実行は OS の関数（monocs_qpu_open・close・execute。os/board/rpi3/qpu.c）、ここはメモリとキャッシュとアセンブラ。
// メモリは ARM の RAM をそのまま GPU に見せる。GPU からの番地はキャッシュを通らない別名（物理アドレス | 0xC0000000。
// raspberrypi/userland の hello_fft と同じ）で、ARM の側は渡す前に書き戻し、受け取る前に捨てる。
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <monocs.h>

#include "monocs_qpu.h"

#define BUS_UNCACHED 0xC0000000U
#define MAX_ALLOCS 256

struct QpuProgram {
    uint32_t *code;     // qpu_alloc のメモリ
    int n;
};

static char err_buf[200];
static struct {
    void *p;
    size_t size;
} allocs[MAX_ALLOCS];
static uint32_t *unif_mem;      // ユニフォーム（qpu_execute ごとに入れ直す）
static size_t unif_cap;

const char *qpu_error(void)
{
    return err_buf;
}

int qpu_open(void)
{
    int n = monocs_qpu_open();
    if (n < 0)
        snprintf(err_buf, sizeof err_buf, "qpu_open: %s", strerror(errno));
    return n;
}

void qpu_close(void)
{
    monocs_qpu_close();
}

uint32_t qpu_bus(const void *p)
{
    return (uint32_t)(uintptr_t)p | BUS_UNCACHED;
}

uint32_t qpu_float(float f)
{
    uint32_t u;
    memcpy(&u, &f, 4);
    return u;
}

#define PAGE 4096
static size_t page_round(size_t n)
{
    return (n + PAGE - 1) & ~(size_t)(PAGE - 1);
}

void *qpu_alloc(size_t size)
{
    size = size ? page_round(size) : PAGE;
    for (int i = 0; i < MAX_ALLOCS; i++)
        if (!allocs[i].p) {
            void *p = aligned_alloc(PAGE, size);
            if (!p)
                return nullptr;
            memset(p, 0, size);
            allocs[i].p = p;
            allocs[i].size = size;
            return p;
        }
    errno = ENOMEM;
    return nullptr;
}

void qpu_free(void *p)
{
    for (int i = 0; p && i < MAX_ALLOCS; i++)
        if (allocs[i].p == p) {
            allocs[i].p = nullptr;
            free(p);
            return;
        }
}

// ARM のキャッシュを書き戻して捨てる（dc civac。GPU が読む前・GPU が書いた後）
static void cache_sync(void)
{
    for (int i = 0; i < MAX_ALLOCS; i++) {
        if (!allocs[i].p)
            continue;
        uintptr_t a = (uintptr_t)allocs[i].p, end = a + allocs[i].size;
        for (; a < end; a += 64)
            __asm__ volatile("dc civac, %0" :: "r"(a) : "memory");
    }
    __asm__ volatile("dsb sy" ::: "memory");
}

QpuProgram *qpu_assemble(const char *src)
{
    uint32_t *words;
    int n = qpu_asm(src, &words, err_buf, sizeof err_buf);
    if (n < 0)
        return nullptr;
    QpuProgram *p = malloc(sizeof *p);
    uint32_t *code = p ? qpu_alloc((size_t)n * 8) : nullptr;
    if (!code) {
        free(p);
        free(words);
        snprintf(err_buf, sizeof err_buf, "out of memory");
        return nullptr;
    }
    memcpy(code, words, (size_t)n * 8);
    free(words);
    p->code = code;
    p->n = n;
    return p;
}

QpuProgram *qpu_assemble_file(const char *path)
{
    FILE *f = fopen(path, "r");
    if (!f) {
        snprintf(err_buf, sizeof err_buf, "%s: %s", path, strerror(errno));
        return nullptr;
    }
    size_t cap = 4096, len = 0;
    char *s = malloc(cap);
    size_t k;
    while (s && (k = fread(s + len, 1, cap - len - 1, f)) > 0) {
        len += k;
        if (len + 1 == cap) {
            char *t = realloc(s, cap *= 2);
            if (!t) {
                free(s);
                s = nullptr;
            } else {
                s = t;
            }
        }
    }
    fclose(f);
    if (!s) {
        snprintf(err_buf, sizeof err_buf, "out of memory");
        return nullptr;
    }
    s[len] = '\0';
    QpuProgram *p = qpu_assemble(s);
    if (!p) {       // 誤りにファイルの名前を付ける
        char tmp[sizeof err_buf];
        snprintf(tmp, sizeof tmp, "%s: %s", path, err_buf);
        snprintf(err_buf, sizeof err_buf, "%s", tmp);
    }
    free(s);
    return p;
}

int qpu_program_length(const QpuProgram *p)
{
    return p ? p->n : 0;
}

void qpu_free_program(QpuProgram *p)
{
    if (!p)
        return;
    qpu_free(p->code);
    free(p);
}

int qpu_execute(QpuProgram *p, int nqpu, const uint32_t *uniforms, int nunif, int timeout_ms)
{
    if (!p || nqpu < 1 || nqpu > 16 || nunif < 0 || (nunif && !uniforms)) {
        errno = EINVAL;
        snprintf(err_buf, sizeof err_buf, "qpu_execute: invalid arguments");
        return -1;
    }
    size_t need = (size_t)nqpu * (size_t)(nunif ? nunif : 1) * 4;
    if (need > unif_cap) {
        qpu_free(unif_mem);
        unif_mem = qpu_alloc(need);
        unif_cap = unif_mem ? page_round(need) : 0;
        if (!unif_mem) {
            snprintf(err_buf, sizeof err_buf, "out of memory");
            return -1;
        }
    }
    if (nunif)
        memcpy(unif_mem, uniforms, (size_t)nqpu * (size_t)nunif * 4);
    uint32_t ua[16];
    for (int q = 0; q < nqpu; q++)
        ua[q] = qpu_bus(unif_mem + (size_t)q * (size_t)nunif);
    cache_sync();
    int r = monocs_qpu_execute(qpu_bus(p->code), ua, nqpu, timeout_ms);
    int e = errno;
    cache_sync();
    if (r < 0) {
        snprintf(err_buf, sizeof err_buf, "qpu_execute: %s", strerror(e));
        errno = e;
    }
    return r;
}
