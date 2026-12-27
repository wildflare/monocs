// シェルの perf: CPU の性能カウンタ（PMU。os/arch/aarch64/pmu.c）で数える
//   perf [-e EV,...] [-c] CMD...     命令の数、キャッシュのアクセスとミスなどを数える
//   （どちらも -s で、サービスのコアも。ssh の暗号などの時間がわかる）
//   perf record [-e EV] [-p N] [-g] CMD...  EV が N 回起きるごとに、動いていた番地を記録し、関数ごとに多い順に並べる
//                                    （-g: 関数ごとに、多い呼び出し元の並び。x30 とフレームポインタをたどったもの）
//
//   perf wait [-n TOP] CMD...      待っていた時間を場所ごとに（os/kernel/waitprof.c）
//
// 関数の名前: アプリのものは、アプリが終わる前に os/slimcc/run.c が付ける。サービスのものは、測り終えてから付ける。カーネルのものは /boot/kernel8.sym
// （ビルドで作る。tools/perf/mksym.py。1 行目に今のカーネルの識別があり、違えば番地のまま出す）で引く。

// strdup の宣言のため
#define _DEFAULT_SOURCE

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../../kernel/kshell.h"
#include "pmu.h"
#include "../../kernel/ksym.h"
#include "../../kernel/svc.h"
#include "../../kernel/waitprof.h"

#define LINE_MAX_LEN 1024

int cmd_perf(int argc, char **argv);

// 3 けたごとにコンマを入れる
static const char *with_commas(uint64_t v, char *buf)
{
    char tmp[32];
    int n = snprintf(tmp, sizeof(tmp), "%llu", (unsigned long long)v);
    int j = 0;
    for (int i = 0; i < n; i++) {
        if (i && (n - i) % 3 == 0)
            buf[j++] = ',';
        buf[j++] = tmp[i];
    }
    buf[j] = 0;
    return buf;
}

static int perf_usage(void)
{
    fprintf(stderr, "usage: perf [-e EVENT,...] [-c] [-s] COMMAND [ARGS...]   数える（-l でイベントの一覧、-s でサービスのコアも）\n"
                    "       perf record [-e EVENT] [-p N] [-n TOP] [-g] [-s] [-o FILE] COMMAND [ARGS...]\n"
                    "                                   EVENT が N 回起きるごとに、動いていた関数を記録する（-g で呼び出し元も）\n"
                    "       perf wait [-n TOP] COMMAND [ARGS...]\n"
                    "                                   どこで・何を・何秒待ったか\n");
    return 2;
}

typedef struct {
    const PmuEvent *ev[PMU_MAX_EVENTS];
    int n;
} Selection;    // 数えるイベント

// -s: サービスのコアも数える
static void want_services(void)
{
    if (svc_running())
        pmu_with_services();
    else
        fprintf(stderr, "perf: -s: no service is running\n");
}

static int list_events(void)
{
    int n;
    const PmuEvent *ev = pmu_events(&n);
    printf("%d counters (and the cycle counter)\n", pmu_counters());
    for (int k = 0; k < n; k++)
        printf("  %-10s %-3s %s\n", ev[k].name, pmu_event_supported(ev[k].num) ? "" : "(-)", ev[k].desc);
    printf("(-): this CPU does not count it. default: inst,l1d,l1d-miss,l1i-miss,l2,l2-miss\n");
    return 0;
}

// -e の「名前,名前…」
static bool select_events(Selection *sel, const char *arg)
{
    int max = pmu_counters();
    char list[LINE_MAX_LEN];
    snprintf(list, sizeof(list), "%s", arg);
    for (char *tok = strtok(list, ","); tok; tok = strtok(nullptr, ",")) {
        const PmuEvent *e = pmu_find_event(tok);
        if (!e) {
            fprintf(stderr, "perf: unknown event '%s' (perf -l)\n", tok);
            return false;
        }
        if (sel->n == max || sel->n == PMU_MAX_EVENTS) {
            fprintf(stderr, "perf: at most %d events\n", max);
            return false;
        }
        sel->ev[sel->n++] = e;
    }
    return true;
}

static int find_selected(const Selection *sel, const char *name, size_t len)
{
    for (int k = 0; k < sel->n; k++)
        if (strlen(sel->ev[k]->name) == len && !strncmp(sel->ev[k]->name, name, len))
            return k;
    return -1;
}

// イベント k の数の後ろに付ける割合: inst は 1 サイクルあたり、「X-miss」は X に対する割合と 1000 命令あたり
static void print_ratio(const Selection *sel, const PmuResult *r, int k, uint64_t cycles)
{
    const char *name = sel->ev[k]->name;
    double count = (double)r->counts[k];
    size_t len = strlen(name);
    if (!pmu_event_supported(sel->ev[k]->num)) {
        fprintf(stderr, "  (not counted by this CPU)");
    } else if (!strcmp(name, "inst") && cycles) {
        fprintf(stderr, "  %.2f per cycle", count / (double)cycles);
    } else if (len > 5 && !strcmp(name + len - 5, "-miss")) {
        int all = find_selected(sel, name, len - 5);
        if (all >= 0 && r->counts[all])
            fprintf(stderr, "  %.2f%% of %s", 100.0 * count / (double)r->counts[all], sel->ev[all]->name);
        int inst = find_selected(sel, "inst", 4);
        if (inst >= 0 && r->counts[inst])
            fprintf(stderr, "  %.2f per 1000 inst", 1000.0 * count / (double)r->counts[inst]);
    }
}

// 結果の表示（stderr。コマンドの出力をリダイレクトしても見えるように）
static void print_stat(const Selection *sel, const PmuResult *r, bool per_core, bool services)
{
    int ncores = 0;
    uint64_t cycles = 0;
    for (int c = 0; c < 4; c++)
        if (r->used_core[c]) {
            ncores++;
            cycles += r->per_core[c][r->n];
        }
    char b[40];
    fprintf(stderr, "\nperf: %s, %d core%s, %llu.%03llu s\n",
            r->app_only ? "while the app ran" : "the whole command", ncores, ncores > 1 ? "s" : "",
            (unsigned long long)(r->elapsed_us / 1000000), (unsigned long long)(r->elapsed_us / 1000 % 1000));
    fprintf(stderr, "  %18s  cycles\n", with_commas(cycles, b));
    for (int k = 0; k < sel->n; k++) {
        fprintf(stderr, "  %18s  %-10s", with_commas(r->counts[k], b), sel->ev[k]->name);
        print_ratio(sel, r, k, cycles);
        fprintf(stderr, "\n");
    }
    for (int c = 0; (per_core || services) && c < 4; c++) {
        if (!r->used_core[c])
            continue;
        fprintf(stderr, "  core %d%s: cycles %s", c, c == SVC_CORE && services ? " (services)" : "", with_commas(r->per_core[c][r->n], b));
        for (int k = 0; k < sel->n; k++)
            fprintf(stderr, ", %s %s", sel->ev[k]->name, with_commas(r->per_core[c][k], b));
        fprintf(stderr, "\n");
    }
}

static int perf_stat(int argc, char **argv)
{
    static const char *const defaults[] = {"inst", "l1d", "l1d-miss", "l1i-miss", "l2", "l2-miss"};
    Selection sel = {0};
    bool per_core = false, services = false;
    int i = 1;
    for (; i < argc && argv[i][0] == '-'; i++) {
        if (!strcmp(argv[i], "-l"))
            return list_events();
        if (!strcmp(argv[i], "-c")) {
            per_core = true;
        } else if (!strcmp(argv[i], "-s")) {
            services = true;
        } else if (!strcmp(argv[i], "-e") && i + 1 < argc) {
            if (!select_events(&sel, argv[++i]))
                return 2;
        } else {
            return perf_usage();
        }
    }
    if (i == argc)
        return perf_usage();
    if (!sel.n)
        for (int k = 0; k < (int)(sizeof(defaults) / sizeof(defaults[0])) && sel.n < pmu_counters(); k++)
            sel.ev[sel.n++] = pmu_find_event(defaults[k]);
    uint16_t nums[PMU_MAX_EVENTS];
    for (int k = 0; k < sel.n; k++)
        nums[k] = sel.ev[k]->num;

    if (services)
        want_services();
    pmu_begin(nums, sel.n);
    int status = kshell_run_argv(argc - i, argv + i);
    PmuResult r;
    pmu_end(&r);
    print_stat(&sel, &r, per_core, services);
    return status;
}


// カーネルの関数名は os/kernel/ksym.c（/boot/kernel8.sym）

// ---- perf record ----

typedef struct {
    const char *name;   // 関数名（番地のままなら buf）
    char buf[24];
    const char *who;    // "app"・サービスの名前・"kernel"
    int count;
    int cores[4];
} Hit;

static int cmp_hit(const void *a, const void *b)
{
    const Hit *x = a, *y = b;
    if (x->count != y->count)
        return x->count > y->count ? -1 : 1;
    return strcmp(x->name, y->name);
}

// サンプルの関数名（アプリ・サービス、カーネル、どちらでもなければ番地を buf に）
static const char *sample_name(const PmuSample *s, bool have_k, char *buf, size_t size, const char **who)
{
    static const char kernel[] = "kernel";
    *who = s->name ? s->who : kernel;
    const char *name = s->name;
    if (!name && have_k)
        name = ksym_at(s->pc);
    if (!name) {
        snprintf(buf, size, "%#llx", (unsigned long long)s->pc);
        name = buf;
    }
    return name;
}

// 呼び出し元の並び（「← A ← B」。同じ名前が続くもの、関数自身は省く）
static void caller_chain(const PmuSample *s, const char *self, bool have_k, char *buf, size_t size)
{
    size_t len = 0;
    const char *prev = self;
    buf[0] = 0;
    for (int c = 0; c < PMU_CALLS && s->calls[c]; c++) {
        const char *name = s->call_names[c];
        char tmp[24];
        if (!name && have_k)
            name = ksym_at(s->calls[c] - 4);
        if (!name) {
            snprintf(tmp, sizeof(tmp), "%#llx", (unsigned long long)s->calls[c]);
            name = tmp;
        }
        if (!strcmp(name, prev))
            continue;
        int w = snprintf(buf + len, size - len, " <- %s", name);
        if (w < 0 || (size_t)w >= size - len)
            break;
        len += (size_t)w;
        prev = s->call_names[c] ? s->call_names[c] : (have_k ? ksym_at(s->calls[c] - 4) : "");
        if (!prev)
            prev = "";
    }
}

typedef struct {
    char chain[160];
    int count;
} Chain;

// 関数 name（who）のサンプルの、多い呼び出し元の並びを 3 つまで表示する
static void print_callers(FILE *f, const PmuSample *s, int n, const char *name, const char *who, bool have_k)
{
    enum { MAXC = 64 };
    static Chain chains[MAXC];
    int nc = 0, other = 0, total = 0;
    for (int k = 0; k < n; k++) {
        char buf[24];
        const char *w;
        if (strcmp(sample_name(&s[k], have_k, buf, sizeof(buf), &w), name) || w != who)
            continue;
        total++;
        char chain[160];
        caller_chain(&s[k], name, have_k, chain, sizeof(chain));
        int c = 0;
        while (c < nc && strcmp(chains[c].chain, chain))
            c++;
        if (c == nc) {
            if (nc == MAXC) {
                other++;
                continue;
            }
            snprintf(chains[nc].chain, sizeof(chains[nc].chain), "%s", chain);
            chains[nc++].count = 0;
        }
        chains[c].count++;
    }
    for (int shown = 0; shown < 3; shown++) {
        int best = -1;
        for (int c = 0; c < nc; c++)
            if (chains[c].count && (best < 0 || chains[c].count > chains[best].count))
                best = c;
        if (best < 0)
            break;
        fprintf(f, "                 %5.1f%%%s\n", 100.0 * chains[best].count / total,
                chains[best].chain[0] ? chains[best].chain : " (no caller)");
        chains[best].count = 0;
    }
    (void)other;
}

typedef struct {
    const PmuEvent *ev;     // -e
    long every;             // -p
    int top;                // -n
    bool callers;           // -g
    bool services;          // -s
    const char *out;        // -o
} RecordOpts;

// オプションを読み、コマンドの位置を返す（誤りは 0）
static int record_options(RecordOpts *o, int argc, char **argv)
{
    int i = 2;
    for (; i < argc && argv[i][0] == '-'; i++) {
        bool has_arg = i + 1 < argc;
        if (!strcmp(argv[i], "-e") && has_arg) {
            o->ev = pmu_find_event(argv[++i]);
            if (!o->ev) {
                fprintf(stderr, "perf: unknown event '%s' (perf -l)\n", argv[i]);
                return 0;
            }
        } else if (!strcmp(argv[i], "-p") && has_arg) {
            o->every = strtol(argv[++i], nullptr, 0);
            if (o->every < 100 || o->every > 1000000000) {
                fprintf(stderr, "perf: -p は 100 から 1000000000 まで\n");
                return 0;
            }
        } else if (!strcmp(argv[i], "-n") && has_arg) {
            o->top = atoi(argv[++i]);
        } else if (!strcmp(argv[i], "-o") && has_arg) {
            o->out = argv[++i];
        } else if (!strcmp(argv[i], "-g")) {
            o->callers = true;
        } else if (!strcmp(argv[i], "-s")) {
            o->services = true;
        } else {
            perf_usage();
            return 0;
        }
    }
    if (i == argc) {
        perf_usage();
        return 0;
    }
    return i;
}

// 関数ごとに数え、多い順に並べる（関数の数は多くないので、名前で線形に探す）。数を nhits に
static Hit *count_hits(const PmuSample *s, int n, bool have_k, int *nhits)
{
    *nhits = 0;
    Hit *hits = calloc((size_t)n + 1, sizeof(Hit));
    for (int k = 0; hits && k < n; k++) {
        char tmp[24];
        const char *who;
        const char *name = sample_name(&s[k], have_k, tmp, sizeof(tmp), &who);
        int h = 0;
        while (h < *nhits && (hits[h].who != who || strcmp(hits[h].name, name)))
            h++;
        if (h == *nhits) {
            if (name == tmp) {
                snprintf(hits[h].buf, sizeof(hits[h].buf), "%s", tmp);
                hits[h].name = hits[h].buf;
            } else {
                hits[h].name = name;
            }
            hits[h].who = who;
            ++*nhits;
        }
        hits[h].count++;
        if (s[k].core < 4)
            hits[h].cores[s[k].core]++;
    }
    if (hits)
        qsort(hits, (size_t)*nhits, sizeof(Hit), cmp_hit);
    return hits;
}

// 関数 1 つの行（割合・数・app か kernel・名前、コアごとの数）
static void format_hit(char *line, size_t size, const Hit *h, int n, bool show_cores)
{
    int len = snprintf(line, size, "  %5.1f%%  %6d  %-6s %s", 100.0 * h->count / n, h->count,
                       h->who, h->name);
    if (!show_cores)
        return;
    len += snprintf(line + len, size - (size_t)len, "  (core");
    for (int c = 0; c < 4; c++)
        if (h->cores[c])
            len += snprintf(line + len, size - (size_t)len, " %d:%d", c, h->cores[c]);
    snprintf(line + len, size - (size_t)len, ")");
}

static int perf_record(int argc, char **argv)
{
    RecordOpts o = {.ev = pmu_find_event("l2-miss"), .every = 10000, .top = 20};
    int i = record_options(&o, argc, argv);
    if (!i)
        return 2;
    if (!pmu_event_supported(o.ev->num))
        fprintf(stderr, "perf: this CPU does not count '%s'; nothing will be recorded\n", o.ev->name);

    if (o.services)
        want_services();
    pmu_record_begin(o.ev->num, (uint32_t)o.every);
    int status = kshell_run_argv(argc - i, argv + i);
    PmuResult r;
    pmu_end(&r);

    if (o.services)
        svc_name_samples();
    int n, lost, nhits;
    const PmuSample *s = pmu_samples(&n, &lost);
    const char *why = nullptr;
    bool have_k = ksym_load(&why);
    Hit *hits = count_hits(s, n, have_k, &nhits);

    char b[40];
    fprintf(stderr, "\nperf record: %s every %s, %d samples%s, %s, %llu.%03llu s\n", o.ev->name,
            with_commas((uint64_t)o.every, b), n, lost ? " (some were dropped)" : "",
            r.app_only ? "while the app ran" : "the whole command",
            (unsigned long long)(r.elapsed_us / 1000000), (unsigned long long)(r.elapsed_us / 1000 % 1000));
    if (!have_k)
        fprintf(stderr, "  (kernel functions are shown as addresses: %s。tools/uart/nos.py kernel が一緒に送ります)\n",
                why);
    FILE *f = o.out ? fopen(o.out, "w") : nullptr;
    if (o.out && !f)
        fprintf(stderr, "perf: %s: cannot write\n", o.out);
    for (int h = 0; h < nhits; h++) {
        char line[256];
        format_hit(line, sizeof(line), &hits[h], n, r.used_core[1] || r.used_core[2] || r.used_core[3]);
        if (h < o.top)
            fprintf(stderr, "%s\n", line);
        if (f)
            fprintf(f, "%s\n", line);
        if (o.callers && h < o.top)
            print_callers(stderr, s, n, hits[h].name, hits[h].who, have_k);
    }
    if (nhits > o.top)
        fprintf(stderr, "  ... %d more%s\n", nhits - o.top, o.out ? "" : " (-n で増やす、-o FILE で全部を書く)");
    if (f)
        fclose(f);
    free(hits);
    return status;
}

int cmd_perf(int argc, char **argv)
{
    if (argc > 1 && !strcmp(argv[1], "record"))
        return perf_record(argc, argv);
    if (argc > 1 && !strcmp(argv[1], "wait"))
        return cmd_perf_wait(argc, argv);
    return perf_stat(argc, argv);
}
