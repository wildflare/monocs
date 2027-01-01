// コンパイルしてつなぐ: 使えるコアで分担したコンパイル、進み具合の表示、OS の関数の表とのリンク

#define _DEFAULT_SOURCE     // open_memstream・fmemopen（実行ファイルの読み書き）
#include <stdlib.h>
#include <string.h>
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#include "../kernel/klog.h"
#include "../libc/heap.h"
#include "run.h"
#include "cache.h"
#include "../kernel/smp.h"
#include "../api/api.h"
#include "report.h"
#include "timer.h"
#include "../kernel/apptls.h"
#include "../kernel/svc.h"
#include "run_int.h"
#include "par.h"

#define CODE_ALIGN 4096
// memlink は TLS の変数を "tls:名前" で探し、TP（TPIDR_EL0）からのオフセットを受け取る
// （オフセットはどのコアでも同じ。cc/libslimcc.h の SlimccResolver）
static void *resolve(const char *name, void *ctx)
{
    (void)ctx;
    report_note(name);      // cc --report（os/slimcc/report.c。覚えている間だけ）
    bool tls = !strncmp(name, "tls:", 4);
    if (tls)
        name += 4;
    for (size_t i = 0; i < os_api_count; i++) {
        const struct os_api_entry *e = &os_api_table[i];
        if (strcmp(e->name, name) != 0 || e->tls != tls)
            continue;
        if (!tls)
            return (void *)e->addr;
        const char *addr = ((const void *(*)(void))e->addr)();
        return (void *)(addr - (const char *)cpu_thread_pointer());
    }
    return nullptr;
}

// 機械語・定数・変数は、それぞれの塊から（os/kernel/execmem.c。命令キャッシュとの整合は memlink.c が取る）。サービスの
// 変数だけは、カーネル用のヒープから（アプリの変数の塊に入れない）
static int code_owner;
static bool data_in_heap;
static size_t no_room;      // 取れなかった場所の大きさ（run_link_objs）

static void *alloc_area(size_t size, SlimccArea area)
{
    void *p = area == SLIMCC_DATA && data_in_heap
                  ? aligned_alloc(CODE_ALIGN, (size + CODE_ALIGN - 1) / CODE_ALIGN * CODE_ALIGN)
                  : exec_alloc(size, area == SLIMCC_CODE ? EXEC_CODE : area == SLIMCC_CONST ? EXEC_CONST : EXEC_DATA, code_owner);
    if (!p)
        no_room = size;
    return p;
}

static void free_area(void *p, size_t size, SlimccArea area)
{
    (void)size;
    if (!exec_free(p) && area == SLIMCC_DATA)
        free(p);    // サービスの変数
}

int run_compare_names(const void *a, const void *b)
{
    return strcmp(*(char *const *)a, *(char *const *)b);
}

// アプリに渡す定義。_POSIX_MONOTONIC_CLOCK は「CLOCK_MONOTONIC がある」の印で、本来は OS（unistd.h）が決める。
// picolibc は RTEMS のときしか定義せず、time.h が CLOCK_MONOTONIC を隠すので、Monocs（os/libc/posix.c の
// clock_gettime）が持つことをここで知らせる。picolibc・カーネルのビルド（slimcc コマンド）には渡さない
// _POSIX_THREADS は pthread がある印（os/libc/pthread.c）。_POSIX_PRIORITY_SCHEDULING は sched_setscheduler などがある印
// （2026-12-03。picolibc の sched.h がこれで宣言を隠す。中身は os/libc/pthread.c。受け付けて覚えるだけ）。_SC_NPROCESSORS_* などは picolibc の unistd.h にないので
// ここで渡す（値は os/libc/syscalls.c の sysconf と同じ）
// コンパイルがメモリを多く使った（cc/libslimcc.c が SLIMCC_MEM_REPORT 以上のとき呼ぶ）: dmesg に残す（2026-11-20。vim の
// regexp.c の 1 つの関数が中間表現で 240MB を使い、3 コアで同時にコンパイルしてヒープが尽きた。どこが重いかを残す）
void slimcc_mem_report(const char *path, size_t zone_bytes, const char *big_fn, size_t big_fn_bytes)
{
    klog_printf("cc: %s used %zu MB (the largest function in the IR: %s, %zu MB)", path, zone_bytes >> 20,
                big_fn[0] ? big_fn : "-", big_fn_bytes >> 20);
}

// ---- 進み具合（2026-11-21。ユーザーの「キャッシュをクリアして vim を起動すると数十秒待たされるが、フリーズか
// コンパイル中か判断できない」から） ----
// run・名前で動かすソースのプログラムの読み込みが PROGRESS_AFTER_US を超えたら、標準エラー（端末のときだけ。
// nos.py・ssh のコマンドの出力やリダイレクトには混ぜない）に「名前: compiling 57/134 files」を出し、
// 同じ行を書き換える。キャッシュから読むだけなら loading、つなぐ間は linking。終わったら行を消してから動かす。
// 書くのは、ファイルが 1 つ終わったときと、コンパイラが関数を 1 つ出し終えたとき（slimcc_progress。どのコアからも）
#define PROGRESS_AFTER_US   500000
#define PROGRESS_EVERY_US   200000
struct progress run_prog;     // 0 で始まる（atomic_flag も 0 が外れ）

void progress_write(const char *what)
{
    uint64_t hits, misses;
    if (!what) {
        cache_stats(&hits, &misses);
        what = misses != run_prog.misses0 ? "compiling" : "loading";
    }
    // 終わりの \r: カーソルを行の頭に置く（コンパイラの誤りのメッセージが、この行の頭から上書きして始まるように）
    fprintf(stderr, "\r\033[K%s: %s %d/%d files\r", run_prog.name, what, atomic_load(&run_prog.done),
            atomic_load(&run_prog.total));
    atomic_store(&run_prog.shown, true);
}

static void progress_tick(void)
{
    if (!atomic_load_explicit(&run_prog.on, memory_order_relaxed))
        return;
    uint64_t now = timer_now_us();
    if (now < atomic_load(&run_prog.next_us) || atomic_flag_test_and_set_explicit(&run_prog.busy, memory_order_acquire))
        return;
    if (atomic_load(&run_prog.on) && now >= atomic_load(&run_prog.next_us)) {
        atomic_store(&run_prog.next_us, now + PROGRESS_EVERY_US);
        progress_write(nullptr);
    }
    spin_unlock(&run_prog.busy);
}

void slimcc_progress(void)
{
    progress_tick();
}

// #include のファイルが見つからなかったとき（cc/libslimcc.h の slimcc_include_hint。2026-11-21）: 同じ名前のファイルが
// 共有のライブラリ（/usr/lib/名前/ の直下か inc/・include/）にあれば、-l名前 の付け忘れとみて案内を返す
// （例: #include <monocs_pwm.h> を -lpwm なしで）。勝手につながないのは、Linux の gcc と同じ動きにしておくため。
// エラーのときだけ呼ばれるので、ふだんのコンパイルの速さには関係しない
const char *slimcc_include_hint(const char *filename)
{
    static _Thread_local char hint[320];
    static const char *const subdirs[] = { "", "inc/", "include/" };
    if (!filename || !*filename || filename[0] == '/' || strstr(filename, ".."))
        return nullptr;
    DIR *d = opendir("/usr/lib");
    if (!d)
        return nullptr;
    const char *found = nullptr;
    char lib[64];
    struct dirent *e;
    while (!found && (e = readdir(d))) {
        // slimcc（コンパイラのヘッダー）と firmware はライブラリではない
        if (e->d_name[0] == '.' || !strcmp(e->d_name, "slimcc") || !strcmp(e->d_name, "firmware") ||
            strlen(e->d_name) >= sizeof(lib))
            continue;
        for (size_t i = 0; i < sizeof(subdirs) / sizeof(subdirs[0]); i++) {
            char path[512];
            struct stat st;
            snprintf(path, sizeof(path), "/usr/lib/%s/%s%s", e->d_name, subdirs[i], filename);
            if (stat(path, &st) == 0 && S_ISREG(st.st_mode)) {
                strcpy(lib, e->d_name);
                found = lib;
                break;
            }
        }
    }
    closedir(d);
    if (!found)
        return nullptr;
    snprintf(hint, sizeof(hint),
             "note: %s is in the library /usr/lib/%s; add -l%s (run -l%s FILE, cc -l%s, or LDLIBS = -l%s in the Makefile)",
             filename, found, found, found, found, found);
    return hint;
}

void progress_begin(const char *path)
{
    atomic_store(&run_prog.shown, false);
    if (!path || !isatty(2))
        return;
    const char *end = path + strlen(path);
    while (end > path + 1 && end[-1] == '/')
        end--;
    const char *b = end;
    while (b > path && b[-1] != '/')
        b--;
    size_t len = (size_t)(end - b);
    if (len > 2 && !strncmp(end - 2, ".c", 2))
        len -= 2;
    snprintf(run_prog.name, sizeof run_prog.name, "%.*s", (int)len, b);
    uint64_t hits;
    cache_stats(&hits, &run_prog.misses0);
    atomic_store(&run_prog.done, 0);
    atomic_store(&run_prog.total, 1);
    atomic_store(&run_prog.next_us, timer_now_us() + PROGRESS_AFTER_US);
    atomic_store(&run_prog.on, true);
}

// 書いている途中のコアを待って止める
void progress_end(void)
{
    if (!atomic_exchange(&run_prog.on, false))
        return;
    spin_lock(&run_prog.busy);
    spin_unlock(&run_prog.busy);
}

typedef struct {
    char **names;
    const Flags **flags;    // ファイルごとのオプション（アプリとライブラリで違う）
    SlimccObj **objs;
    int n;
    atomic_int next;
    atomic_bool failed;
    bool cached;            // run: コンパイルのキャッシュを使う（os/slimcc/cache.c）
} CompileJob;

static void compile_worker(void *arg)
{
    CompileJob *j = arg;
    // コア 0 と同じくカーネル用のヒープから（2026-11-21。アプリの中の system() で動かすときも、ほかのコアは
    // 深さ 0 で始まるので、呼んだアプリのヒープから取っていた。そのアプリが終わると捨てられるのに、コンパイラは
    // コアごとの状態に覚えていて、次のコンパイルで free: invalid pointer が出た）
    malloc_kernel_begin();
    slimcc_cache_files(true);   // 同じヘッダーを読む .c をまとめてコンパイルするので、読んだものを使い回す
    while (!atomic_load(&j->failed)) {
        int i = atomic_fetch_add(&j->next, 1);
        if (i >= j->n)
            break;
        j->objs[i] = j->flags[i]->too_many ? nullptr
                     : j->cached ? cache_compile(j->names[i], &j->flags[i]->opt, j->flags[i]->key)
                                 : slimcc_compile(j->names[i], nullptr, &j->flags[i]->opt);
        if (!j->objs[i])
            atomic_store(&j->failed, true);
        atomic_fetch_add(&run_prog.done, 1);
        progress_tick();
    }
    slimcc_cache_files(false);
    par_help();                 // ほかのコアのファイルを手伝う（大きな 1 つが残っているとき。par.c）
    slimcc_release();
    malloc_kernel_end();
}

// ファイルを分担してコンパイルし、1 つのプログラムにつなぐ（make の SRCS の代わり）
// s の .c をすべてコンパイルする（使えるコアで分担）。結果の配列（n 個）を返す。失敗したら NULL
SlimccObj **run_compile_many(Sources *s, bool cached)
{
    int n = s->n;
    SlimccObj **objs = calloc((size_t)n, sizeof(SlimccObj *));
    if (!objs)
        return nullptr;
    CompileJob job = {.names = s->names, .flags = s->flags, .objs = objs, .n = n, .cached = cached};
    atomic_store(&run_prog.total, n);
    if (cached)
        cache_begin();
    bool started[SMP_MAX_CORES] = {};
    par_reset();
    par_busy(0, true);
    for (int c = 1; c < smp_cores() && c < n; c++) {
        par_busy(c, true);
        started[c] = smp_run(c, compile_worker, &job);
        if (!started[c])
            par_busy(c, false);
    }
    compile_worker(&job);
    for (int c = 1; c < SMP_MAX_CORES; c++)
        if (started[c] && !smp_wait(c))
            atomic_store(&job.failed, true);
    par_reset();
    if (atomic_load(&job.failed)) {
        for (int i = 0; i < n; i++)
            slimcc_free_obj(objs[i]);
        free(objs);
        return nullptr;
    }
    return objs;
}

void run_free_objs(SlimccObj **objs, int n)
{
    for (int i = 0; i < n; i++)
        slimcc_free_obj(objs[i]);
    free(objs);
}

// プログラムをコンパイルして、つなぐ前の結果（*n 個）を返す。失敗したら NULL。
// path がフォルダなら Makefile のプログラムの .c（なければ中の .c。サブフォルダも）と、つなぐライブラリ。
// Makefile・compile_flags.txt のオプションを先に、コマンドで指定したものを後に（-std= は後のものが勝つ）
SlimccObj **run_compile_program(const char *path, const char *src, const char *const *flags, bool cached, int *n)
{
    Flags f;
    init_flags(&f);
    for (int i = 0; flags && flags[i]; i++)
        if (slimcc_parse_opt_info(flags[i]))
            cached = false;     // -fopt-info: 知らせるために、必ずコンパイルする（結果も残さない）
    struct stat st;
    SlimccObj **objs = nullptr;
    *n = 0;
    if (path && !src && stat(path, &st) == 0 && S_ISDIR(st.st_mode)) {
        Sources s = {0};
        LibSet ls = {0};
        FolderConf conf;
        if (run_load_folder(&s, path, &f, &conf, flags)) {
            if (!s.n) {
                fprintf(stderr, "%s: no .c files\n", path);
            } else if (run_add_libraries(&s, &ls, &f)) {
                objs = run_compile_many(&s, cached);
                *n = s.n;
            }
        }
        run_free_sources(&s);
        run_free_libs(&ls);
        run_free_folder(&conf);
        return objs;
    }
    add_flags(&f, flags, "run");
    if (path && !src && f.nlib) {
        // 1 つのファイルと、つなぐライブラリ（run -l名前 FILE.c）
        Sources s = {0};
        LibSet ls = {0};
        if (run_add_source(&s, path, &f) && run_add_libraries(&s, &ls, &f)) {
            objs = run_compile_many(&s, cached);
            *n = s.n;
        }
        run_free_sources(&s);
        run_free_libs(&ls);
        return objs;
    }
    SlimccObj *obj;
    if (f.too_many)
        return nullptr;
    par_reset();    // 前のコンパイルが途中で止められていたら、その印が残っている
    if (path && !src && cached) {
        cache_begin();
        obj = cache_compile(path, &f.opt, f.key);
    } else if (path && !src) {
        obj = slimcc_compile(path, nullptr, &f.opt);
    } else {
        obj = slimcc_compile(path ? path : "<cc>", src, &f.opt);
    }
    slimcc_release();
    if (!obj)
        return nullptr;
    objs = malloc(sizeof *objs);
    if (!objs) {
        slimcc_free_obj(obj);
        return nullptr;
    }
    objs[0] = obj;
    *n = 1;
    return objs;
}

// TLS の変数を置き始める位置（TP から）。アプリなら今のアプリの TLS の後ろ（os/kernel/apptls.c）、サービスなら
// svc_tls_base（コア 3 の TLS の、ほかのサービスの後ろ。2026-12-18）
static int64_t tls_base_for(bool service)
{
    return service ? svc_tls_base() : apptls_next_base();
}

// つないだ結果のうち、プログラムが動いている間ずっと残るもの（cc/memlink.c が呼ぶ）は、低い番地に置く。つなぐ間だけの表
// まで低い番地を探していて、大きなプログラム（curl）では空きを延べ 3,000 万個たどっていた（2026-12-28）
void *slimcc_keep_alloc(size_t size)
{
    malloc_low_begin();
    void *p = malloc(size);
    malloc_low_end();
    return p;
}

static void say_no_room(void)
{
    fprintf(stderr, "link error: out of memory (%zu bytes)\n", no_room);
}

// again があれば、場所が取れなかったときに何も出さずに *again を true にする。呼んだ側は部品（objs など）を返してから
// run_link_again を呼び、true なら読み込みから 1 回やり直す
SlimccImage *run_link_objs(SlimccObj **objs, int n, bool service, int owner, bool *again)
{
    no_room = 0;
    code_owner = owner;
    data_in_heap = service;
    slimcc_link_areas(alloc_area, free_area);
    slimcc_link_tls_base(tls_base_for(service));
    exec_write_begin();
    SlimccImage *img = slimcc_link_many(objs, n, resolve, nullptr, nullptr, nullptr);
    exec_write_end();
    if (!img && no_room) {
        if (again)
            *again = true;
        else
            say_no_room();
    }
    return img;
}

// 部品を返した後の空きなら、足りるか。大きなコンパイルの後は、キャッシュを捨てても、つないでいる部品そのものが高い番地に
// 残ってヒープを縮められず、大きな配列を持つプログラムの場所が取れないことがある（2026-12-30）。足りなければ、知らせて false
bool run_link_again(void)
{
    malloc_trim_kernel();
    if (no_room < malloc_room())
        return true;
    say_no_room();
    return false;
}

// プログラムを読み込んで、OS の関数とつなぐ（実行はしない。サービス、os/kernel/svc.c）: 実行ファイルならそれを、
// ソース（.c・フォルダ）ならコンパイルして（キャッシュあり）
SlimccImage *slimcc_load_program(const char *path, bool service)
{
    if (slimcc_plan_hook)
        slimcc_plan_hook(path);     // Makefile が変わっていれば .monocs-plan を書き直させる（os/slimcc/plan.c）
    if (slimcc_is_executable(path))
        return load_executable(path, service);
    int n;
    SlimccObj **objs = run_compile_program(path, nullptr, nullptr, true, &n);
    if (!objs)
        return nullptr;
    SlimccImage *img = run_link_objs(objs, n, service, EXEC_KEEP, nullptr);
    run_free_objs(objs, n);
    return img;
}
