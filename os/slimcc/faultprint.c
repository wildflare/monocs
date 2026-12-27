// 止まったアプリの表示: 場所（関数・ファイル・行）、ソースの行、呼び出し元、run -g の局所変数。perf の関数名も

#define _DEFAULT_SOURCE     // open_memstream・fmemopen（実行ファイルの読み書き）
#include <stdlib.h>
#include <string.h>
#include "pmu.h"
#include "fault.h"
#include "../kernel/ksym.h"
#include "../kernel/waitprof.h"
#include "run_int.h"

// perf record のサンプルのうち、このアプリの番地のものに関数名を付ける（アプリのコードと記号表を捨てる前に）。
// 名前は複製して取っておく（同じ名前は 1 つ。カーネル用のヒープ）
static const char *intern_name(const char *name)
{
    static const char **names;
    static int nnames, capnames;
    for (int i = 0; i < nnames; i++)
        if (!strcmp(names[i], name))
            return names[i];
    if (nnames == capnames) {
        int cap = capnames ? capnames * 2 : 256;
        const char **p = realloc(names, sizeof(char *) * (size_t)cap);
        if (!p)
            return nullptr;
        names = p;
        capnames = cap;
    }
    size_t len = strlen(name) + 1;
    char *copy = malloc(len);
    if (copy) {
        memcpy(copy, name, len);
        names[nnames++] = copy;
    }
    return copy;
}

void slimcc_name_samples(SlimccImage *img, const char *who)
{
    who = intern_name(who);
    int n;
    PmuSample *s = pmu_samples_mut(&n);
    for (int i = 0; i < n; i++) {
        size_t off;
        if (!s[i].name) {
            const char *name = slimcc_symbol_at(img, (const void *)s[i].pc, &off);
            if (name) {
                s[i].name = intern_name(name);
                s[i].who = who;
                s[i].off = off;
            }
        }
        for (int c = 0; c < PMU_CALLS; c++) {
            if (s[i].call_names[c] || !s[i].calls[c])
                continue;
            // 戻り先は呼び出しの次の命令なので、1 つ前（呼び出しの命令）で引く
            const char *name = slimcc_symbol_at(img, (const void *)(s[i].calls[c] - 4), &off);
            if (name)
                s[i].call_names[c] = intern_name(name);
        }
    }
}

void run_name_samples(SlimccImage *img)
{
    slimcc_name_samples(img, "app");
}

// perf wait の、アプリの中の呼び出し元に名前を付ける（いちばん近いものには行も）
void run_name_waits(SlimccImage *img)
{
    int n;
    WaitSite *s = waitprof_sites(&n);
    for (int i = 0; i < n; i++)
        for (int c = 0; c < WAIT_APP_CALLS && s[i].app[c]; c++) {
            size_t off;
            const void *at = (const void *)(s[i].app[c] - 4);
            const char *name = slimcc_symbol_at(img, at, &off), *file;
            int line;
            if (s[i].app_names[c] || !name)
                continue;
            char text[160];
            if (slimcc_line_at(img, at, &file, &line)) {
                const char *base = strrchr(file, '/');
                snprintf(text, sizeof text, "%s (%s:%d)", name, base ? base + 1 : file, line);
                name = text;
            }
            s[i].app_names[c] = intern_name(name);
        }
}

// アプリを動かす。アプリの実行中（アプリが system() を呼んだ）なら入れ子: 子のアプリの終わりの片付け（開いた
// ファイル・接続を閉じる、メモリを捨てる、端末を戻す）は子の分だけにして、外側のアプリの状態（端末のモード・termios・
// pid）を退避して戻す。アプリを動かしたときは終了の値、動かせなかったら -1。止められたときは 128 + シグナルの番号（Ctrl-C 130、例外 139）、timeout の期限は 124
// アプリが止まった場所（os/arch/aarch64/fault.c が例外・Ctrl-C で記録したもの）を、関数名に直して出す。アプリの関数は
// アプリの記号表（slimcc_symbol_at）、カーネルの関数（アプリが呼んだ OS API の中など）は /boot/kernel8.sym。
// where に、いちばん上（止まった関数）を入れる（dmesg 用）
extern char __tdata_start[];    // カーネルのコード・定数の終わり（os/board/rpi3/linker.ld）

static void name_addr(SlimccImage *img, uint64_t addr, char *buf, size_t size)
{
    size_t off;
    const char *name = slimcc_symbol_at(img, (const void *)addr, &off);
    if (name) {
        snprintf(buf, size, "%s+%#zx", name, off);
        return;
    }
    const char *why;
    uint64_t koff;
    const char *kname = ksym_load(&why) ? ksym_at_off(addr, &koff) : nullptr;
    if (kname && addr >= 0x80000 && addr < (uint64_t)__tdata_start)
        snprintf(buf, size, "%s+%#llx [kernel]", kname, (unsigned long long)koff);
    else
        snprintf(buf, size, "%#llx", (unsigned long long)addr);
}

// ソースの n 行目を出す（落ちたときの表示。行の表から。2026-12-03）
static void print_source_line(const char *file, int n)
{
    FILE *fp = fopen(file, "r");
    if (!fp)
        return;
    char buf[256];
    int line = 1;
    bool at_start = true;
    while (fgets(buf, sizeof buf, fp)) {
        size_t len = strlen(buf);
        bool whole = len && buf[len - 1] == '\n';
        if (line == n) {
            if (at_start)
                fprintf(stderr, "  %5d | ", n);
            if (whole)
                buf[--len] = '\0';
            fputs(buf, stderr);
            if (whole)
                break;
            at_start = false;
            continue;
        }
        if (whole)
            line++;
        if (line > n)
            break;
    }
    if (line == n)
        fputc('\n', stderr);
    fclose(fp);
}

// 関数の名前と、わかればソースの位置（「 (FILE:LINE)」）
static void where_of(SlimccImage *img, uint64_t addr, char *buf, size_t size, const char **file, int *line)
{
    name_addr(img, addr, buf, size);
    *file = nullptr;
    *line = 0;
    if (slimcc_line_at(img, (const void *)addr, file, line)) {
        size_t n = strlen(buf);
        snprintf(buf + n, size - n, " (%s:%d)", *file, *line);
    }
}

// 文字列を "…" で（最大 max 文字。制御文字は \n などに）
static void quote_str(const char *s, size_t len, bool more, char *out, size_t cap)
{
    size_t o = 0;
    out[o++] = '"';
    size_t i = 0;
    for (; i < len && o + 6 < cap; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c == '"' || c == '\\')
            o += (size_t)snprintf(out + o, cap - o, "\\%c", c);
        else if (c == '\n')
            o += (size_t)snprintf(out + o, cap - o, "\\n");
        else if (c < 0x20 || c == 0x7f)
            o += (size_t)snprintf(out + o, cap - o, "\\x%02x", c);
        else
            out[o++] = (char)c;
    }
    out[o++] = '"';
    if ((more || i < len) && o + 4 < cap)
        o += (size_t)snprintf(out + o, cap - o, "...");
    out[o] = '\0';
}

static void format_var(const DbgVar *v, uint64_t fp, char *out, size_t cap)
{
    uint64_t addr = fp + (uint64_t)v->addr;
    uint8_t b[16] = {0};
    int sz = v->size;
    if (v->kind != DV_CHARARRAY && v->kind != DV_OTHER && (sz <= 0 || sz > 16)) {
        snprintf(out, cap, "?");
        return;
    }
    if (v->kind != DV_OTHER && v->kind != DV_CHARARRAY && !fault_read(addr, b, (uint64_t)sz)) {
        snprintf(out, cap, "(unreadable)");
        return;
    }
    uint64_t u = 0;
    memcpy(&u, b, sz > 8 ? 8 : (size_t)sz);
    int64_t s = sz >= 8 ? (int64_t)u : (int64_t)(u << (64 - 8 * sz)) >> (64 - 8 * sz);
    switch (v->kind) {
    case DV_SIGNED: snprintf(out, cap, "%lld", (long long)s); return;
    case DV_UNSIGNED: snprintf(out, cap, "%llu", (unsigned long long)u); return;
    case DV_BOOL: snprintf(out, cap, "%s", u ? "true" : "false"); return;
    case DV_CHAR:
        if (u >= 0x20 && u < 0x7f)
            snprintf(out, cap, "%d '%c'", (int)u, (int)u);
        else
            snprintf(out, cap, "%d", (int)u);
        return;
    case DV_FLOAT: {
        float x;
        memcpy(&x, b, 4);
        snprintf(out, cap, "%g", (double)x);
        return;
    }
    case DV_DOUBLE: {
        double x;
        memcpy(&x, b, 8);
        snprintf(out, cap, "%g", x);
        return;
    }
    case DV_PTR: snprintf(out, cap, "0x%llx", (unsigned long long)u); return;
    case DV_CHARPTR: {
        char s2[48], q[160];
        size_t k = 0;
        if (u) {    // 先を 1 文字ずつ（読めるところまで）
            while (k < sizeof s2 - 1 && fault_read(u + k, &s2[k], 1) && s2[k])
                k++;
        }
        if (!u || (k == 0 && !fault_read(u, s2, 1))) {
            snprintf(out, cap, "0x%llx", (unsigned long long)u);
            return;
        }
        s2[k] = '\0';
        quote_str(s2, k, k == sizeof s2 - 1, q, sizeof q);
        snprintf(out, cap, "0x%llx %s", (unsigned long long)u, q);
        return;
    }
    case DV_CHARARRAY: {
        char s2[48], q[160];
        size_t k = v->size < (int)sizeof s2 - 1 ? (size_t)v->size : sizeof s2 - 1;
        if (!fault_read(addr, s2, k)) {
            snprintf(out, cap, "(unreadable)");
            return;
        }
        size_t len = strnlen(s2, k);
        quote_str(s2, len, len == k && (size_t)v->size > k, q, sizeof q);
        snprintf(out, cap, "%s", q);
        return;
    }
    default: snprintf(out, cap, "{...}"); return;
    }
}

// fn（始まりの番地）の局所変数を fp のフレームから出す（run -g でコンパイルした関数だけ）
static void print_frame_vars(SlimccImage *img, uint64_t pc, uint64_t fp)
{
    size_t off;
    const char *name = slimcc_symbol_at(img, (const void *)pc, &off);
    int n = 0;
    const DbgVar *vars = name ? dbg_vars_of(img, pc - off, &n, nullptr) : nullptr;
    if (!vars || !n || fp < 0x80000 || (fp & 7))
        return;
    int col = fprintf(stderr, "    %s:", name);
    for (int i = 0; i < n; i++) {
        char val[192], item[320];
        format_var(&vars[i], fp, val, sizeof val);
        int tl = (int)strcspn(vars[i].type, "|");    // 「表示用の名前|型の形」
        int len = snprintf(item, sizeof item, " %s = %s (%.*s)%s", vars[i].name, val, tl, vars[i].type,
                           i + 1 < n ? "," : "");
        if (col + len > 100 && i > 0) {
            fprintf(stderr, "\n     ");
            col = 5;
        }
        fputs(item, stderr);
        col += len;
    }
    fputc('\n', stderr);
}

void run_print_fault(SlimccImage *img, char *where, size_t size)
{
    where[0] = '\0';
    const FaultRecord *r = fault_get();
    if (!r)
        return;
    char buf[160];
    const char *file;
    int line;
    where_of(img, r->pc, buf, sizeof buf, &file, &line);
    fprintf(stderr, "  at %s%s\n", buf, r->core ? " (on another core: a thread)" : "");
    if (file)
        print_source_line(file, line);
    snprintf(where, size, "%s", buf);
    // 呼び出し元: x30（葉の関数のとき、まだフレームに積んでいない）と、フレームをたどった戻り先（同じものは 1 回）
    uint64_t prev = r->pc;
    uint64_t list[FAULT_FRAMES + 1];
    int n = 0;
    list[n++] = r->lr;
    for (int i = 0; i < r->nframes; i++)
        list[n++] = r->frames[i];
    // run -g の変数: 出した関数ごとに（番地とフレーム）。x30 の呼び出し元は、止まった関数がフレームを作っていない（葉）
    uint64_t vpc[FAULT_FRAMES + 2], vfp[FAULT_FRAMES + 2];
    int nv = 0;
    vpc[nv] = r->pc;
    vfp[nv++] = r->fps[0];
    for (int i = 0; i < n; i++) {
        uint64_t a = list[i];
        if (a == 0 || a == prev || (i == 0 && r->nframes > 0 && r->frames[0] == a))
            continue;
        prev = a;
        where_of(img, a - 4, buf, sizeof buf, &file, &line);   // 戻り先の 1 つ前（呼んだ命令）
        if (!strncmp(buf, "app_call+", 9))
            break;      // ここから下はアプリを動かしたシェル（Monocs）の側
        // x30 が止まった関数の中を指すときは、前に呼んだ関数の戻り先が残っているだけ（呼び出し元ではない）
        size_t fn = strcspn(where, "+");
        if (i == 0 && !strncmp(buf, where, fn) && buf[fn] == '+')
            continue;
        fprintf(stderr, "  from %s\n", buf);
        if (file)
            print_source_line(file, line);
        vpc[nv] = a - 4;
        vfp[nv++] = r->fps[i];      // list[i]（i ≥ 1）は frames[i - 1] で、そのフレームは fps[i]。x30 なら fps[0]
    }
    if (nv && dbg_vars_any(img)) {
        fprintf(stderr, "  local variables:\n");
        for (int i = 0; i < nv; i++)
            print_frame_vars(img, vpc[i], vfp[i]);
    }
}
