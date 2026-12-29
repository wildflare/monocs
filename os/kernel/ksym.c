// カーネルの関数名（/boot/kernel8.sym。ビルドで作る。tools/perf/mksym.py。1 行目に今のカーネルの識別があり、違えば
// 使わない）。perf record（os/arch/aarch64/perf.c）と、アプリが落ちたときの表示（os/slimcc/run.c）が使う
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ksym.h"
#include "fnv.h"
#include "../libc/heap.h"
// カーネルの識別: .text・.rodata（0x80000〜__tdata_start）の FNV-1a（tools/perf/mksym.py も同じ計算）
extern char __tdata_start[];
static uint64_t kernel_id;

static uint64_t ksym_kernel_id(void)
{
    if (!kernel_id) {
        const char *text = (const char *)0x80000;
        kernel_id = fnv64(FNV_OFFSET, text, (size_t)(__tdata_start - text)) | 1;
    }
    return kernel_id;
}

typedef struct {
    uint64_t addr;
    const char *name;       // ksym_text の中
} KSym;

// 表は、読んだ中身と番地の順の一覧の 2 つの塊だけで持つ。ずっと残るので低い番地から（2026-12-29。前は名前を 1 つずつ
// strdup していて、大きなコンパイルの後にアプリが落ちると、約 6,000 個の名前が広い空きのあちこちに散らばり、カーネル用の
// ヒープを縮められなくなった: 空きが 340MB あっても、system() の子がメモリを取れなかった）
static char *ksym_text;
static KSym *ksyms;
static int nksyms;
static uint64_t ksyms_id;       // 読んだ表のカーネルの識別（0 = 読んでいない）

static int cmp_ksym(const void *a, const void *b)
{
    const KSym *x = a, *y = b;
    return x->addr < y->addr ? -1 : x->addr > y->addr;
}

static void *keep_alloc(size_t n)
{
    malloc_kernel_begin();
    malloc_low_begin();
    void *p = malloc(n);
    malloc_low_end();
    malloc_kernel_end();
    return p;
}

// ファイルの中身を ksym_text に読む（終わりに 0 を付ける）
static bool read_text(FILE *f)
{
    long size;
    if (fseek(f, 0, SEEK_END) || (size = ftell(f)) <= 0 || fseek(f, 0, SEEK_SET))
        return false;
    ksym_text = keep_alloc((size_t)size + 1);
    if (!ksym_text || fread(ksym_text, 1, (size_t)size, f) != (size_t)size)
        return false;
    ksym_text[size] = '\0';
    return true;
}

static void forget(void)
{
    free(ksyms);
    free(ksym_text);
    ksyms = nullptr;
    ksym_text = nullptr;
    nksyms = 0;
}

// 今のカーネルの表を読む。なければ・違うカーネルのものなら false（理由を why に）
bool ksym_load(const char **why)
{
    uint64_t id = ksym_kernel_id();
    if (ksyms_id == id)
        return true;
    FILE *f = fopen("/boot/kernel8.sym", "r");
    if (!f)
        f = fopen("/kernel8.sym", "r");     // 2026-11-13 より前の SD カード（ルートに置いていた）
    if (!f) {
        *why = "/boot/kernel8.sym がありません";
        return false;
    }
    forget();
    bool ok = read_text(f);
    fclose(f);
    unsigned long long fid = 0;
    if (!ok || sscanf(ksym_text, "# monocs-kernel-sym %llx", &fid) != 1 || fid != id) {
        forget();
        *why = ok ? "/boot/kernel8.sym は今のカーネルのものではありません" : "/boot/kernel8.sym を読めません";
        return false;
    }
    size_t lines = 0;
    for (const char *p = ksym_text; *p; p++)
        lines += *p == '\n';
    ksyms = keep_alloc(sizeof(KSym) * (lines + 1));
    if (!ksyms) {
        forget();
        *why = "/boot/kernel8.sym を読むメモリがありません";
        return false;
    }
    // 1 行に「番地（16 進） 名前」
    for (char *p = strchr(ksym_text, '\n'); p && *++p; ) {
        char *end = strchr(p, '\n'), *name;
        if (end)
            *end = '\0';
        uint64_t a = strtoull(p, &name, 16);
        if (name != p && *name == ' ' && name[1])
            ksyms[nksyms++] = (KSym){a, name + 1};
        p = end;
    }
    qsort(ksyms, (size_t)nksyms, sizeof(KSym), cmp_ksym);
    ksyms_id = id;
    return true;
}

const char *ksym_at(uint64_t addr)
{
    return ksym_at_off(addr, nullptr);
}

const char *ksym_at_off(uint64_t addr, uint64_t *off)
{
    int lo = 0, hi = nksyms - 1, best = -1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        if (ksyms[mid].addr <= addr) {
            best = mid;
            lo = mid + 1;
        } else {
            hi = mid - 1;
        }
    }
    if (best < 0)
        return nullptr;
    if (off)
        *off = addr - ksyms[best].addr;
    return ksyms[best].name;
}

