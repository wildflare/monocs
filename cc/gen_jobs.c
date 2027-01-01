// 読み終えた関数をためて、まとめて作る。いくつかのコアで手分けもする（2027-01-01。docs/slimcc-compile-speed.md の 13・14）
//
// 構文木が GEN_BATCH を超えるか、ファイルを読み終えたら、ためた関数を全部作る。作る間は読み進めないので、見える宣言は、どのコアが
// いつ作っても同じ。区切る所も構文木の量だけで決まる。作る側がほかの関数を見るのは、自分より前に読んだもの（gen_ready）だけ。
// だから、出すコードは手分けしてもしなくても 1 バイトも変わらない。
//
// 手分けの決まり:
//   - 始める順（order）は先に決める。ある関数が見うる関数（前に読んだもので、呼び出しをたどって届くもの）は、必ず先に始める。
//     待つ相手はいつも order で前のものなので、待ち合って止まることはない。大きい関数は、見る相手を先に済ませて早めに始める
//   - 手伝うコアは、オプション・型などを写して使い（GEN_SHARED）、自分のゾーンに確保する。ゾーンは番号ごとに次のまとまりでも使い、
//     ファイルの終わりに頼んだコアのものにする（helper_state）
//   - 手伝いの間は、誤りの表示も変数を増やすこともしない。そうなったら全員がやめて（gen_par_check）、残りを頼んだコアが
//     読んだ順に作り直す。メモリが足りなかったときも同じ。誤りの文も順番も、1 コアのときと変わらない
//
// 作る側から、読む側が書く変数を新しく読むときは GEN_SHARED に足す。漏れは cc-test の 19 が見つける

#include "parse_int.h"
#include "ir_int.h"
#include "libslimcc.h"

#define GEN_BATCH (16 << 20)
#define NEVER_INLINE (512 << 10)    // 構文木がこれより大きい関数は、展開しない（gen_big）

typedef struct {
  Obj *fn;
  Arena arena;      // 構文木（cur が NULL なら、後ろの関数のものと一緒: OpenMP で切り出した関数）
  size_t size;      // その量
  bool keep;        // 途中でやめたときの ast_arena_keep
} GenJob;

TLS static GenJob *jobs;
TLS static int njobs, capjobs;
TLS static size_t jobs_size;
TLS static bool one_by_one;     // 前と同じく、1 つ読むたびに作る（メモリが足りなかったときのやり直し。libslimcc.c）
TLS bool job_grouped;           // 2 つ以上をためた（1 つずつにすれば、使うメモリが減る）
TLS static int gen_seq_last;    // 読み終えた関数の数

void job_start(bool one) {
  one_by_one = one;
  job_grouped = false;
}

int job_count(void) {
  return gen_seq_last;
}

// 読み終えた関数を、作る一覧に足す
void job_push(Obj *fn) {
  if (njobs == capjobs)
    GrowArr(jobs, &capjobs);
  fn->gen_seq = ++gen_seq_last;
  jobs[njobs++] = (GenJob){.fn = fn};
  job_grouped |= njobs > 1;
}

// 宣言を 1 つ読み終えた: その中に関数があれば、構文木（ast_arena）を作るまで残す。なければ捨てる
void job_end_decl(void) {
  if (!njobs || jobs[njobs - 1].arena.cur) {
    arena_off(&ast_arena);
    return;
  }
  GenJob *j = &jobs[njobs - 1];
  j->arena = ast_arena;
  j->size = arena_size(&ast_arena);
  jobs_size += j->size;
  j->fn->gen_big = j->size > NEVER_INLINE;
  ast_arena.cur = NULL;
  if (one_by_one || jobs_size > GEN_BATCH)
    job_flush();
}

bool job_pending(void) {
  return njobs;
}

// caller の中に、callee（関数を指す式）の呼び出しがあった（読む側から）
void job_note_call(Obj *caller, Node *callee, bool in_loop) {
  while (callee && (callee->kind == ND_CAST || callee->kind == ND_ADDR || callee->kind == ND_DEREF))
    callee = callee->m.lhs;
  if (!caller || !callee || callee->kind != ND_VAR || callee->m.var->ty->kind != TY_FUNC)
    return;
  Obj *fn = callee->m.var;
  if (!fn->once_caller && in_loop && fn->gen_seq)
    fn->once_caller = caller;
  if (fn->last_caller == caller)
    return;
  fn->last_caller = caller;
  if (caller->ncallees == caller->capcallees)
    GrowArr(caller->callees, &caller->capcallees);
  caller->callees[caller->ncallees++] = fn;
}

// 構文木を分け合う関数のまとまり（ふつうは 1 つ）の終わり
static int unit_last(GenJob *js, int i) {
  while (!js[i].arena.cur)
    i++;
  return i;
}

static void gen_wake(void);
TLS static GenJob *cur_unit;    // 作っているまとまりの終わり（構文木を持つもの）

// js[first..last] を作る（もう作ったものは除く）。作る間に足す節は、その関数の構文木の続きに
static void gen_unit(GenJob *js, int first, int last) {
  cur_unit = &js[last];
  ast_arena = js[last].arena;
  ast_arena_keep = js[last].keep;
  for (int i = first; i <= last; i++) {
    if (js[i].fn->gen_done)
      continue;
    emit_text(js[i].fn);
    if (i < last) {
      js[i].fn->gen_done = true;
      gen_wake();
    }
  }
  cur_unit = NULL;
  arena_off(&ast_arena);
  js[last].fn->gen_done = true;     // 構文木を片付けた（残す印を付けた）後で
  gen_wake();
}

static void gen_serial(GenJob *js, int n) {
  for (int i = 0, last; i < n; i = last + 1) {
    last = unit_last(js, i);
    if (!js[last].fn->gen_done)
      gen_unit(js, i, last);
  }
}

TLS static int gen_seq_cur;     // 作っている関数の番号

void gen_begin(Obj *fn) {
  gen_seq_cur = fn->gen_seq;
}

#ifndef SLIMCC_LIBRARY

bool gen_ready(Obj *fn) {
  return fn->gen_seq && fn->gen_seq < gen_seq_cur && !fn->gen_big;
}

void gen_par_check(void) {
}

static void gen_wake(void) {
}

void job_flush(void) {
  gen_serial(jobs, njobs);
  ast_arena.cur = NULL;
  njobs = 0;
  jobs_size = 0;
}

#else

#include <setjmp.h>
#include <stdatomic.h>

#ifndef PAR_MIN                 // make slimcc-jit-par は 1（小さなファイルでも手分けする。試験用）
#define PAR_MIN (128 << 10)     // 構文木がこれより少なければ、手分けしない
#endif
#define PAR_HELPERS 7           // 手伝うコアの数の上限
#define PAR_BIG 24              // 早めに始める大きな関数の数

// 手伝うコアに写す変数（作る間は、どのコアも読むだけ）
#define GEN_SHARED \
  X(opt_data_sections) X(opt_debug_vars) X(opt_direct) X(opt_fake_always_inline) X(opt_fcommon) X(opt_femulated_tls) \
  X(opt_fixits) X(opt_fn_align) X(opt_fp_contract) X(opt_fpic) X(opt_fpie) X(opt_func_sections) X(opt_g) X(opt_info) X(opt_ir) \
  X(opt_line_info) X(opt_optimize) X(opt_reuse_stack) X(opt_sched) X(opt_std) X(opt_strict_aliasing) X(opt_unroll) \
  X(opt_use_plt) X(opt_vectorize) X(opt_visibility) X(opt_werror) X(is_iso_std) X(free_alloc) \
  X(ty_void) X(ty_bool) X(ty_nullptr) X(ty_pchar) X(ty_char) X(ty_short) X(ty_int) X(ty_long) X(ty_llong) X(ty_uchar) \
  X(ty_ushort) X(ty_uint) X(ty_ulong) X(ty_ullong) X(ty_float) X(ty_double) X(ty_ldouble) X(ty_size_t) X(ty_ptrdiff_t) \
  X(ty_intmax_t) X(ty_uintmax_t) X(ty_eval_int) X(ty_char16_t) X(ty_char32_t) X(ty_wchar_t) \
  X(symbols) X(scope) X(display_files)

typedef struct {
#define X(v) __typeof__(v) v;
  GEN_SHARED
#undef X
} GenShared;

// 手伝うコアが、次のまとまりでも使うもの
typedef struct {
  ZoneChunks zone;
  Pool *pools;          // 構文木の塊
  IrPool ir;            // 中間表現の塊
} HelperState;

typedef struct {
  FuncObj *emitted;
  char big_fn[128];
  size_t big_bytes;
  bool finished;
} Helper;

typedef struct {
  GenJob *jobs;
  int *order, n;                // まとまりの始めの番号を、始める順に
  atomic_int next;              // 次に始めるもの
  atomic_bool stop;             // やめた（残りは頼んだコアが 1 つずつ）
  atomic_bool hard;             // 作り直せない所でやめた（コンパイルの初めからやり直す）
  atomic_int nhelpers;
  GenShared shared;
  SlimccFragTab *frags;
  HelperState *state;
  Helper h[PAR_HELPERS];
} Batch;

TLS static Batch *batch;        // 手分けしている間だけ
TLS static jmp_buf batch_jb;
TLS static HelperState helper_state[PAR_HELPERS];

// 関数ができた（か、やめた）ことを、待っているコアに知らせる
static void gen_wake(void) {
  if (batch && slimcc_par_wake)
    slimcc_par_wake();
}

// 手分けしている間なら、このコアはやめる（戻らない）。誤りを表示する前・変数を増やす前に呼ぶ
void gen_par_check(void) {
  if (batch)
    longjmp(batch_jb, 1);
}

// 呼ばれる関数 fn が、作っている関数より前に読んだものか（大きさなどがわかっていて、展開してよいか調べられる）。大きすぎれば偽。
// ほかのコアが作っている途中なら、終わるまで待つ
bool gen_ready(Obj *fn) {
  if (!fn->gen_seq || fn->gen_seq >= gen_seq_cur || fn->gen_big)
    return false;
  while (!fn->gen_done) {
    if (!batch)
      internal_error();
    if (batch->stop)
      gen_par_check();
    if (slimcc_par_pause && !slimcc_par_pause())
      gen_par_check();      // 仲間のコアが落ちた
  }
  return true;
}

// order の順に取って作る。手伝うコア（h が NULL でない）は、その前に支度をする
static void gen_loop(Batch *b, Helper *h) {
  batch = b;
  if (setjmp(batch_jb)) {
    b->stop = true;
    gen_wake();
    if (emit_abort())
      b->hard = true;
    if (cur_unit) {
      cur_unit->arena = ast_arena;
      cur_unit->keep = ast_arena_keep;
    }
  } else {
    if (h)
      arena_on(&cc1_arena);     // 作る間に足す型
    for (int k; !b->stop && (k = b->next++) < b->n;)
      gen_unit(b->jobs, b->order[k], unit_last(b->jobs, b->order[k]));
  }
  batch = NULL;
  cur_unit = NULL;
  ast_arena_keep = false;
  ast_arena.cur = NULL;
}

// 手伝いを終える前に、頼んだコアのものから手を離す（片付けで捨てないように）
static void let_go(void) {
  slimcc_frag_share(NULL);
  symbols = (HashMap){0};
  display_files = (StringArray){0};
  batch = NULL;
  cur_unit = NULL;
  ast_arena_keep = false;
  ast_arena.cur = NULL;
}

TLS static bool helping;

// 前の手伝いの途中で落ちていたら（libslimcc.c の drop_broken から）
void job_drop_helper(void) {
  if (helping)
    let_go();
  helping = false;
}

static void gen_helper(void *arg) {
  Batch *b = arg;
  int k = b->nhelpers++;
  Helper *h = &b->h[k];
  slimcc_helper_begin(&b->state[k].zone);
  helping = true;
#define X(v) v = b->shared.v;
  GEN_SHARED
#undef X
  slimcc_frag_share(b->frags);
  ir_pool_load(&b->state[k].ir);
  pools_give(b->state[k].pools);
  gen_loop(b, h);
  ir_pool_save(&b->state[k].ir);
  const char *name;
  ir_mem_biggest(&name, &h->big_bytes);
  snprintf(h->big_fn, sizeof(h->big_fn), "%s", name);
  h->emitted = emitted_take();
  b->state[k].pools = pools_take();
  cc1_arena.cur = NULL;
  let_go();
  helping = false;
  slimcc_helper_end(&b->state[k].zone);
  h->finished = true;
}

// 始める順を決める
static void gen_order(Batch *b) {
  GenJob *js = b->jobs;
  int n = njobs, base = js[0].fn->gen_seq;
  int *start = malloc(sizeof(int) * n);         // 関数 → まとまりの始め
  int *mark = calloc(n, sizeof(int));           // まとまりの始め → 調べた回
  bool *done = calloc(n, 1);
  int *work = malloc(sizeof(int) * n);
  b->order = malloc(sizeof(int) * n);
  for (int i = 0, last; i < n; i = last + 1) {
    last = unit_last(js, i);
    for (int k = i; k <= last; k++)
      start[k] = i;
  }
  for (int r = 1; r <= PAR_BIG; r++) {
    int u = -1;
    for (int i = 0; i < n; i++)
      if (!done[start[i]] && (u < 0 || js[i].size > js[unit_last(js, u)].size))
        u = start[i];
    if (u < 0 || js[unit_last(js, u)].size < PAR_MIN / 4)
      break;
    // u から呼び出しをたどって届く、前に読んだもの
    int nw = 0;
    work[nw++] = u;
    mark[u] = r;
    while (nw) {
      int x = work[--nw];
      for (int i = x; i <= unit_last(js, x); i++)
        for (int k = 0; k < js[i].fn->ncallees; k++) {
          int c = js[i].fn->callees[k]->gen_seq - base;     // 前にまとめて作ったものは負（本体がなければ 0 - base）
          if (c < 0 || start[c] >= u || mark[start[c]] == r)
            continue;
          mark[start[c]] = r;
          work[nw++] = start[c];
        }
    }
    for (int i = 0; i <= u; i++)
      if (start[i] == i && mark[i] == r && !done[i]) {
        b->order[b->n++] = i;
        done[i] = true;
      }
  }
  for (int i = 0; i < n; i++)
    if (start[i] == i && !done[i])
      b->order[b->n++] = i;
  free(start);
  free(mark);
  free(done);
  free(work);
}

// もう手伝いはない（ファイルの終わり）: 手伝うコアのゾーンを、このコアのものにする
void job_finish(void) {
  for (int i = 0; i < PAR_HELPERS; i++) {
    zone_give(&helper_state[i].zone);
    pools_give(helper_state[i].pools);
  }
  memset(helper_state, 0, sizeof(helper_state));
}

// 手分けして作る。できなければ false
static bool gen_parallel(void) {
  if (!slimcc_par_start || njobs < 2 || jobs_size < PAR_MIN || one_by_one || opt_g || opt_debug_vars || opt_info)
    return false;
  Batch *b = calloc(1, sizeof(Batch));
  b->jobs = jobs;
#define X(v) b->shared.v = v;
  GEN_SHARED
#undef X
  b->frags = slimcc_frag_tab();
  b->state = helper_state;
  gen_order(b);
  int started = slimcc_par_start(gen_helper, b, MIN(PAR_HELPERS, b->n - 1));
  if (!started)
    return false;
  gen_loop(b, NULL);
  slimcc_par_wait();
  for (int i = 0; i < b->nhelpers; i++) {
    Helper *h = &b->h[i];
    if (!h->finished) {
      memset(&b->state[i], 0, sizeof(HelperState));     // 落ちたコアが持ったまま（そのコアが次に使うときに返す）
      continue;
    }
    started--;
    emitted_give(h->emitted);
    ir_mem_merge(h->big_fn, h->big_bytes);
  }
  if (started)
    b->hard = true;     // 手伝うコアが落ちた: 作ったものが失われたので、初めから 1 コアで
  if (b->hard || b->stop)
    job_finish();       // 作り直す分のメモリを、手伝いの残りからも使えるように
  if (b->hard) {
    slimcc_out_of_memory();
  } else if (b->stop) {
    for (int i = 0; i < njobs; i++)
      for (int k = 0; !jobs[i].fn->gen_done && k < jobs[i].fn->ncallees; k++)
        if (jobs[i].fn->callees[k]->once_caller == jobs[i].fn)
          jobs[i].fn->callees[k]->ir_once = false;
    gen_serial(jobs, njobs);
  }
  return true;
}

// 一覧の関数を全部作る
void job_flush(void) {
  if (!gen_parallel())
    gen_serial(jobs, njobs);
  ast_arena.cur = NULL;
  njobs = 0;
  jobs_size = 0;
}

#endif

void job_reset(void) {
  free(jobs);
  jobs = NULL;
  njobs = capjobs = 0;
  jobs_size = 0;
  gen_seq_last = gen_seq_cur = 0;
  cur_unit = NULL;
#ifdef SLIMCC_LIBRARY
  job_finish();
#endif
}
