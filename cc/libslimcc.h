// slimcc-a64 をライブラリとして使うための API（Monocs のカーネルや、Linux 上の確認用プログラムから使う）
//
// C のソースをメモリ上でコンパイルし（slimcc_compile）、メモリに配置してリロケーションを解決し
// （slimcc_link）、関数のアドレスを得る（slimcc_symbol）。ドライバ（main.c）のように
// プロセスの起動や一時ファイルは使わない。何度呼んでもよい。
#pragma once

#include <stddef.h>
#include <stdio.h>
#include <stdbool.h>

typedef struct SlimccObj SlimccObj;
typedef struct SlimccImage SlimccImage;

typedef struct {
  const char *const *include_paths; // -I に相当する追加のパス（NULL で終わる。NULL 可）
  const char *const *defines;       // -D に相当する "NAME" か "NAME=VALUE"（NULL で終わる。NULL 可）
  const char *std;                  // -std= に相当する "c11"、"gnu17"、"c23"、"gnu2y" など（NULL なら gnu17）
  const char *const *undefines;     // -U に相当する名前（NULL で終わる。NULL 可。-D の後に反映する）
  const char *const *system_include_paths; // -isystem に相当するパス（NULL で終わる。NULL 可）
  bool nostdinc;                    // -nostdinc（プラットフォームのシステムのパスを使わない）
  bool function_sections;           // -ffunction-sections
  bool openmp;                      // -fopenmp（#pragma omp を使う。ランタイムは Monocs の os/libc/omp.c）
  bool no_schedule;                 // -fno-schedule-insns2（命令を並べ替えない。cc/sched_*.c）
  bool no_strict_aliasing;          // -fno-strict-aliasing（型による別名の判定をしない。cc/ir_*.c）
  bool no_unroll;                   // -fno-unroll-loops（ループを展開しない。cc/ir_*.c）
  bool no_vectorize;                // -fno-tree-vectorize（ループをベクトルの命令にしない。cc/ir_vec.c）
  bool no_fp_contract;              // -ffp-contract=off（a*b + c を 1 つの命令にまとめない。まとめると丸めが 1 回になる）
  bool debug_vars;                  // run -g: 最適化しない今までのコード生成で、変数の表（.slimcc_vars）を出す（2026-12-03）
  bool line_info;                   // 命令にソースの行を付け、行の表を作る（slimcc_line_at。落ちたときの表示。2026-12-03）
  bool near_externs;                // 定義していない変数も、GOT を通さず adrp で直接（つなぐ相手がすべて ±4GB の中にあるとき。Monocs の
                                    // アプリ。届かなければ、つなぐときに誤りになる。2026-12-27）
  int opt_info;                     // -fopt-info の値（slimcc_parse_opt_info。0 なら何も知らせない。cc/ir_report.c）
  bool fixits;                      // -fdiagnostics-parseable-fixits（誤りの直し方を、プログラムが読める形でも出す）
  const char *const *forced_includes; // -include FILE（ソースの頭で #include "FILE" したのと同じ。NULL で終わる。NULL 可）
} SlimccOptions;

// run・cc・slimcc-jit に共通の -f… のオプションを opt に。知らないものなら false
bool slimcc_set_foption(SlimccOptions *opt, const char *a);

// "-fopt-info"・"-fopt-info-vec-missed" などを SlimccOptions の opt_info の値に。読めなければ 0
int slimcc_parse_opt_info(const char *arg);

// コンパイルがメモリを多く使った（ゾーン（1 回のコンパイルの確保）の合計が SLIMCC_MEM_REPORT バイト以上）ときに呼ぶ
// 関数。使う側（Monocs のカーネル。os/slimcc/run.c が dmesg に書く）が定義すれば呼ばれる（弱いシンボル。2026-11-20）。
// ファイル、合計、中間表現でいちばん多く使った関数とその量（バイト）
#define SLIMCC_MEM_REPORT (64u << 20)
__attribute__((weak)) void slimcc_mem_report(const char *path, size_t zone_bytes, const char *big_fn,
                                             size_t big_fn_bytes);

// コンパイルが関数を 1 つ出し終えるたびに呼ぶ関数（弱いシンボル。使う側が定義すれば呼ばれる。2026-11-21。Monocs の
// カーネルが、時間のかかるコンパイルの進み具合を画面に出す: os/slimcc/run.c）。どのコアからも呼ばれる
__attribute__((weak)) void slimcc_progress(void);

// 1 つのファイルを、いくつかのコアで手分けしてコンパイルする（弱いシンボル。2027-01-01。cc/gen_jobs.c。定義しなければ 1 コアで。
// 出すコードはどちらでも同じ）。start は、空いているコアで fn(arg) を始め、始めた数（max まで。0 でもよい）を返す。wait は、
// 始めたものが全部終わるまで待つ。pause は、ほかのコアの関数ができるのを待つ間に繰り返し呼ばれる（短く休む。仲間のコアが落ちて、もう
// できないなら偽）。wake は、関数が 1 つできるたびに呼ばれる（pause で眠っているコアを起こす）。pause・wake はなくてもよい
__attribute__((weak)) int slimcc_par_start(void (*fn)(void *), void *arg, int max);
__attribute__((weak)) void slimcc_par_wait(void);
__attribute__((weak)) bool slimcc_par_pause(void);
__attribute__((weak)) void slimcc_par_wake(void);

// つないだ結果のうち、slimcc_free_image まで残るものの確保（free で返せるもの）。なければ malloc
__attribute__((weak)) void *slimcc_keep_alloc(size_t size);

// #include のファイルが見つからなかったときに呼ぶ関数（弱いシンボル。2026-11-21）。使う側（Monocs のカーネル。
// os/slimcc/run.c）が、直し方の案内（「note: … add -lpwm」など。改行なしの 1 行）を返せば、エラーの文に添える。
// 案内がなければ NULL。どのコアからも呼ばれる（返す文字列は、そのコアが次に呼ぶまで使える）
__attribute__((weak)) const char *slimcc_include_hint(const char *filename);

// path のファイル、または source（NULL でなければ、path はファイル名の表示だけに使う）をコンパイルする。
// エラーなら、メッセージを stderr に出して NULL を返す
SlimccObj *slimcc_compile(const char *path, const char *source, const SlimccOptions *opt);
void slimcc_free_obj(SlimccObj *obj);

// path（.c、.S、.s）をコンパイルし、ELF の .o を output に書く（slimcc -c と同じ結果）。
// 成功なら 0。エラーならメッセージを stderr に出して 1
int slimcc_compile_file(const char *path, const char *output, const SlimccOptions *opt);

// 外部のシンボル（関数・変数）のアドレスを返す。見つからなければ NULL。
// TLS の変数（initial-exec の参照）は "tls:名前" で呼ばれ、TP（TPIDR_EL0）からのオフセットを返す
typedef void *SlimccResolver(const char *name, void *ctx);

// 実行できるメモリを確保・解放する関数
typedef void *SlimccAlloc(size_t size);
typedef void SlimccFree(void *p, size_t size);

// obj を alloc で確保したメモリに配置し、リロケーションを解決する。エラーなら NULL
SlimccImage *slimcc_link(SlimccObj *obj, SlimccResolver *resolve, void *ctx,
                         SlimccAlloc *alloc, SlimccFree *free_mem);
// 最後の slimcc_compile（呼んだコアで）が読んだファイル（ソースとヘッダー。開いたときのパス）。
// 次のコンパイルまで有効
const char *const *slimcc_deps(int *n);
// 最後の slimcc_compile が調べて、なかったパス（ヘッダーの検索など）。次のコンパイルまで有効
const char *const *slimcc_absent(int *n);
// 最後の slimcc_compile の結果が、読んだファイル（とその有無）だけで決まるか（__DATE__・__TIME__・
// __TIMESTAMP__ を使ったら false）
bool slimcc_cacheable(void);

// 次のコンパイルまで持っているもの（上の slimcc_deps・slimcc_absent、オプションの表）を返す。呼んだコアの分だけ。
// 小さなものでも、コンパイルの大きなメモリの上に残ると、使う側のヒープを縮められない（Monocs。2026-12-27）
void slimcc_release(void);

// コンパイルした結果をファイルに書く・読む（キャッシュ用。形式は asm_save.c の asm_obj_save）。
// 読み込みは、壊れていれば NULL
bool slimcc_obj_save(SlimccObj *obj, FILE *out);
SlimccObj *slimcc_obj_load(FILE *in);
// メモリの上の [p, p + n) から読む（FILE より速い: fmemopen の fread は 1 バイトずつ読む。2026-11-20）
SlimccObj *slimcc_obj_load_mem(const void *p, size_t n);

// on の間（呼んだコアで）、読んだファイルの中身と、ファイルがあるかを覚えておき、次のコンパイルで使う
// （同じヘッダーを読む .c をまとめてコンパイルするとき用。間にファイルが変わらないこと）。off で捨てる
void slimcc_cache_files(bool on);

// 複数のオブジェクトを 1 つのプログラムとしてつなぐ（STB_LOCAL のシンボルはそれぞれのオブジェクトの中だけで引く）
SlimccImage *slimcc_link_many(SlimccObj *const *objs, int nobj, SlimccResolver *resolve, void *ctx,
                              SlimccAlloc *alloc, SlimccFree *free_mem);
void *slimcc_symbol(SlimccImage *img, const char *name);
// addr を含む（addr 以下でいちばん近い）シンボルの名前（img の外なら NULL）。*off に addr との差（perf record）
const char *slimcc_symbol_at(SlimccImage *img, const void *addr, size_t *off);
// addr の命令のソースの位置（line_info でコンパイルしたもの。2026-12-03）。わからなければ false
bool slimcc_line_at(SlimccImage *img, const void *addr, const char **file, int *line);
// 行の表の i 番目（番地の順。file が NULL の項目は、そこから先の位置がわからない）。なければ false（run -d）
bool slimcc_line_entry(SlimccImage *img, int i, const void **addr, const char **file, int *line);
// run -g（debug_vars）の変数の表の i 番目の範囲（.slimcc_vars。形は cc/gen_debug.c の emit_var_table）。なければ false
bool slimcc_debug_vars(SlimccImage *img, int i, const void **data, size_t *size);
void slimcc_free_image(SlimccImage *img);
// つないだプログラムの置き場所は 3 つに分かれる: 機械語、書き換えない定数（文字列リテラル・const・GOT）、データ
// （.data・.bss・TLS のひな形）
typedef enum { SLIMCC_CODE, SLIMCC_CONST, SLIMCC_DATA, SLIMCC_NAREA } SlimccArea;
// 場所と大きさ（なければ大きさ 0）。Monocs がつないだ結果を覚えて使い回すため
void slimcc_image_range(SlimccImage *img, SlimccArea area, void **mem, size_t *size);
// 次に（呼んだコアで）つなぐプログラムを、場所ごとに別々に確保する（2026-12-26。Monocs は、機械語と定数を読み出し専用、
// 機械語のほかを実行禁止にする）。呼ばなければ、3 つを slimcc_link の alloc の 1 つの確保に並べる
typedef void *SlimccAreaAlloc(size_t size, SlimccArea area);
typedef void SlimccAreaFree(void *p, size_t size, SlimccArea area);
void slimcc_link_areas(SlimccAreaAlloc *alloc, SlimccAreaFree *free_area);
// アプリの TLS の変数（_Thread_local。2026-12-11）: 次に（呼んだコアで）つなぐプログラムの TLS の変数を、TP から
// base バイト先から置く（境界にそろえる）。負なら置かない（つなぐときの誤り。前からの振る舞い）
void slimcc_link_tls_base(long long base);
// つないだプログラムの TLS: TP からの位置 *off から *size バイト。初めの *init_size バイトは *init の写し、残りは 0。
// TLS の変数がなければ false。*init はデータの中
bool slimcc_image_tls(SlimccImage *img, const void **init, size_t *init_size, size_t *size, size_t *off);
