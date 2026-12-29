// run（プログラムを作って動かす）の中だけの宣言: run.c・flags.c・sources.c・build.c・exefile.c・imgcache.c・watch.c・faultprint.c
// ほかの部分は run.h を読む

#pragma once

#include "plan.h"
#include "debug.h"
#include "../kernel/spin.h"
#include "../kernel/execmem.h"

// 共有のライブラリ（-l名前）の置き場所。ライブラリは C のソースのまま置き、アプリと一緒にコンパイルしてつなぐ
#define LIB_DIR "/usr/lib"

#define MAX_LIBS 16
// コンパイラのオプション（-std=、-D、-U、-I）と、つなぐライブラリ（-l）。文字列は呼び出し側が持ち続けること
#define MAX_FLAGS 256     // -D・-U・-I それぞれの数（-D は Monocs が渡す app_defines の分も含む）

typedef struct Flags {
    SlimccOptions opt;
    char key[1024];     // オプションを表す文字列（キャッシュのキー）
    const char *defines[MAX_FLAGS + 2];
    const char *undefines[MAX_FLAGS + 1];
    const char *includes[MAX_FLAGS + MAX_LIBS + 1];
    const char *forced[MAX_FLAGS + 1];  // -include FILE（2026-11-20、vim）
    int nforced;
    bool want_include;                  // 前が -include（次がファイル）
    int ndef, nundef, ninc;
    char libs[MAX_LIBS][256];       // /lib/名前
    char lib_inc[MAX_LIBS][260];    // -I に足す /lib/名前（includes が指す）
    int nlib;
    char self_inc[260];             // ライブラリ自身の /lib/名前（ライブラリの .c が自分のヘッダーを探せるように）
    bool too_many;                  // 上の表に入りきらないオプションがあった（コンパイルしない）
    bool key_full;                  // key に入りきらなかった（終わりを全部の文字列のハッシュにする）
    uint64_t key_hash;              // key に足した文字列全部の FNV-1a
} Flags;

struct progress {
    atomic_bool on, shown;
    atomic_int done, total;
    _Atomic uint64_t next_us;   // 次に書いてよい時刻
    atomic_flag busy;
    uint64_t misses0;           // 始めのキャッシュの外れの数（増えたらコンパイルしている）
    char name[64];
};

// ファイルを分担してコンパイルする（コアごとに slimcc の状態を持つので、同時にコンパイルできる。
// tools/selfhost/build.c と同じ）。どのコアが何を受け持っても、つなぐ順は名前の順なので結果は同じ

// コンパイルするファイルの一覧
typedef struct {
    char **names;
    const Flags **flags;    // それぞれのファイルのオプション
    int n, cap;
} Sources;

// フォルダの設定: Makefile（Linux と同じもの。/usr/bin/make が読んで .monocs-plan に書く。os/slimcc/plan.c）があって、プログラムの .c がわかれば、
// そのオプションと .c。なければ compile_flags.txt と、フォルダの中の .c（.runignore を除く）
typedef struct {
    MakeInfo mk;
    bool make;          // Makefile を使った
    char *keep;         // compile_flags.txt の文字列
} FolderConf;

// つなぐライブラリ。ライブラリは、そのフォルダの Makefile か compile_flags.txt（なければ既定）でコンパイルする
// （アプリのオプションは使わない。ふつうの OS でライブラリを別にビルドするのと同じ。同じライブラリを使う
// アプリどうしでコンパイルのキャッシュも共有できる）。そこに -l があれば、そのライブラリもつなぐ
typedef struct {
    char name[64];
    Flags *f;
    FolderConf conf;    // Makefile・compile_flags.txt の文字列（f が指す）
} Lib;

typedef struct {
    Lib libs[MAX_LIBS];
    int n;
} LibSet;

// ---- flags.c ----
bool add_flag(Flags *f, const char *a);
void init_flags(Flags *f);
void add_flags(Flags *f, const char *const *flags, const char *from);
char *read_compile_flags(const char *dir, Flags *f);

// ---- sources.c ----
bool run_add_source(Sources *s, const char *path, const Flags *f);
void run_free_sources(Sources *s);
bool run_load_folder(Sources *s, const char *dir, Flags *f, FolderConf *c, const char *const *extra);
void run_free_folder(FolderConf *c);
void run_free_libs(LibSet *ls);
bool run_add_libraries(Sources *s, LibSet *ls, const Flags *f);

// ---- build.c ----
int run_compare_names(const void *a, const void *b);
extern struct progress run_prog;
void progress_write(const char *what);
void progress_begin(const char *path);
void progress_end(void);
SlimccObj **run_compile_many(Sources *s, bool cached);
void run_free_objs(SlimccObj **objs, int n);
SlimccObj **run_compile_program(const char *path, const char *src, const char *const *flags, bool cached, int *n);
SlimccImage *run_link_objs(SlimccObj **objs, int n, bool service, int owner, bool *again);  // owner: 機械語の持ち主（exec_alloc）
bool run_link_again(void);

// ---- exefile.c ----
SlimccImage *load_executable(const char *path, bool service);

// ---- faultprint.c ----
void run_name_samples(SlimccImage *img);
void run_name_waits(SlimccImage *img);         // perf wait
void run_print_fault(SlimccImage *img, char *where, size_t size);

// ---- imgcache.c ----
SlimccImage *img_take(const char *key);
bool img_put(const char *key, const char *root, unsigned gen, SlimccImage *img);
void img_release(SlimccImage *img);
bool img_key(const char *path, const char *const *flags, char *key, size_t ksz, char *root, size_t rsz);

// ---- watch.c ----
void watch_note(const char *key);
