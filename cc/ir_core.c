// 中間表現: 確保、ブロックと命令

#include "ir_int.h"

TLS bool opt_strict_aliasing = true; // 型による別名の判定（-fstrict-aliasing・-fno-strict-aliasing。GCC の -O2 と同じ）
TLS bool opt_unroll = true; // ループの展開（-funroll-loops・-fno-unroll-loops）
TLS bool opt_vectorize = true; // ループのベクトル化（-ftree-vectorize・-fno-tree-vectorize。ir_vec*.c）
TLS bool opt_ir = true; // 既定で使う。-fno-slimcc-ir で今までのコード生成だけにする

// 条件の否定（分岐を逆にするとき）
const int cc_inverse[CC_NUM] = {CC_NE, CC_EQ, CC_GE, CC_GT, CC_LE, CC_LT, CC_HS, CC_HI, CC_LS, CC_LO,
                                 CC_PL, CC_HI, CC_LE, CC_LT, CC_FLT};

static uint64_t ir_ptr_hash(void *p) {
  uint64_t x = (uint64_t)(uintptr_t)p;
  x ^= x >> 33;
  x *= 0xff51afd7ed558ccdULL;
  x ^= x >> 33;
  return x;
}

bool ir_set_has(IrSet *s, void *p) {
  if (!s->cap)
    return false;
  for (uint64_t i = ir_ptr_hash(p) & (s->cap - 1);; i = (i + 1) & (s->cap - 1)) {
    if (!s->keys[i])
      return false;
    if (s->keys[i] == p)
      return true;
  }
}

void ir_set_add(IrSet *s, void *p) {
  if (ir_set_has(s, p))
    return;
  if ((s->n + 1) * 2 > s->cap) {
    IrSet t = {.cap = s->cap ? s->cap * 2 : 64};
    t.keys = ir_alloc(t.cap * sizeof(void *));
    for (int i = 0; i < s->cap; i++)
      if (s->keys[i])
        ir_set_add(&t, s->keys[i]);
    *s = t;
  }
  uint64_t i = ir_ptr_hash(p) & (s->cap - 1);
  while (s->keys[i])
    i = (i + 1) & (s->cap - 1);
  s->keys[i] = p;
  s->n++;
}

// 関数ごとの状態
TLS jmp_buf ir_bail;
TLS IrBlock **ir_blocks;
TLS int ir_nblocks, ir_capblocks;
TLS IrBlock *ir_cur;
TLS int ir_nvals;
TLS IrLoop *ir_loops;
TLS int ir_nloops, ir_caploops;

// 計算型の goto（IR_INDBR）
TLS bool ir_has_labelval;    // &&label か goto *p がある
TLS bool *ir_dispatch_to;   // ブロックの番号 → そこへの分岐を、振り分けの写しに替える（ir_dispatch.c）
TLS IrBlock *ir_dispatch;    // goto *p を集める振り分けのブロック
TLS Node **ir_lbl_lists;     // ブロックの local_labels（番号を付ける）
TLS int ir_nlbl_lists, ir_caplbl_lists;
TLS int64_t ir_lbl_lo, ir_lbl_hi;  // この関数で付けた .L.jmp の番号の範囲
TLS IrLabel *ir_labels;
TLS int ir_nlabels, ir_caplabels;
TLS IrSlot *ir_slots;
TLS int ir_nslots, ir_capslots;
TLS int ir_frame;           // 局所変数と逃がした値に使った量（x29 から下）
TLS bool ir_contract_early;  // 積和を作るときにまとめる（ベクトル化したループの残り。ir_fp_contract）
TLS bool ir_has_ld4;        // ld4・st4 がある（v28 も作業用。ir_emit_inst.c の ir_vlist）
TLS bool ir_has_alloca;     // __builtin_alloca を使う（インライン展開しない）
TLS bool ir_stk_params;     // スタックで渡された引数がある（フレームを省かない。[x29 + 16] から読む）
TLS IrSet ir_ssa_vars;      // SSA にする変数
TLS Obj *ir_fn;
TLS IrInst *ir_null_val;    // ND_NULL_EXPR の値（複合代入の左辺の今の値）
TLS IrInst *ir_rtn_ptr;     // 大きな構造体を返す関数: 呼び出し元が x8 で渡した領域

// インラインアセンブリを含む関数: 今までのコード生成と同じく x19・x20 を [x29 - 16] に退避する
// （フレームの形を前提にしたアセンブリがある。test/asm.c）
TLS bool ir_has_asm;
TLS IrInline ir_inlines[IR_INLINE_DEPTH];
TLS int ir_ninlines;
TLS Obj **ir_inlined;      // この関数に展開した関数（出力から参照する）
TLS int ir_ninlined, ir_capinlined;
TLS static void **ir_allocs;
TLS static int ir_nallocs, ir_capallocs;
TLS int ir_bail_line;

// ループの反転・展開で 2 か所目以降に出した分の値の数（インライン展開の大きさの判断から引く。反転の前と
// 同じ関数を展開するように。展開した本体は呼び出し元でも同じく反転・展開される）
TLS int *ir_dup_rng;      // [始め, 終わり) の値の番号の組
TLS int ir_ndup, ir_capdup;

// 関数 1 つ分の確保は塊から切り出し、関数の終わりにまとめて捨てる（ir_free_all）。
// 塊は 8KB から倍々に大きくする（小さな関数で大きな塊をゼロにしないため）
TLS static char *ir_bump, *ir_bump_end;
TLS static size_t ir_chunk_size;

// 命令（IrInst）だけは別に、キャッシュラインの境界にそろえて続けて置く（ir_new_mem。2026-12-11）: どの段も読む欄が
// ちょうど 1 本のキャッシュラインに入り、続けて作った命令が並ぶ
TLS static char *ir_ibump, *ir_ibump_end;

static void *ir_alloc_raw(size_t sz) {
  void *p = calloc(1, sz);
  if (ir_nallocs == ir_capallocs) {
    ir_capallocs = ir_capallocs ? ir_capallocs * 2 : 256;
    ir_allocs = realloc(ir_allocs, ir_capallocs * sizeof(void *));
  }
  ir_allocs[ir_nallocs++] = p;
  return p;
}

// 塊は関数をまたいで使い回し（ir_pool。コンパイルの終わりに忘れる: ir_pool_forget）、切り出すたびに
// その分だけ 0 にする（2026-11-15。前は関数ごとに新しい塊を calloc していた。Monocs の中ではゾーンの free が
// 何もしないので、コンパイルの終わりまで塊が増え続け、キャッシュに載っていないメモリを毎回 0 にしていた）
TLS static char **ir_pool;
TLS static size_t *ir_pool_size;
TLS static int ir_npool, ir_cappool, ir_pool_next;
TLS IrRec *ir_recs_keep;
TLS int ir_capkeep;
TLS const IrRec **frag_order_keep;
TLS int capfrag_keep;

void ir_pool_save(IrPool *p) {
  *p = (IrPool){ir_pool, ir_pool_size, ir_npool, ir_cappool, ir_chunk_size, ir_recs_keep, ir_capkeep, frag_order_keep, capfrag_keep};
}

// 覚えておいた塊を使う（手伝うコア。gen_jobs.c）
void ir_pool_load(const IrPool *p) {
  ir_pool = p->pool;
  ir_pool_size = p->size;
  ir_npool = p->n;
  ir_cappool = p->cap;
  ir_chunk_size = p->chunk;
  ir_recs_keep = p->recs;
  ir_capkeep = p->caprecs;
  frag_order_keep = p->order;
  capfrag_keep = p->caporder;
  ir_pool_next = 0;
}

void ir_pool_forget(void) {
  size_t chunk = ir_chunk_size;
  ir_pool_load(&(IrPool){0});
  ir_chunk_size = chunk;
}

// 関数ごとに中間表現で確保した量（ir_alloc_nz の合計。関数の終わり ir_free_all で、いちばん多い関数を覚える。
// slimcc_set_mem_hook が Monocs の dmesg に書く。2026-11-20）
TLS static size_t ir_fn_bytes;
TLS const char *ir_cur_fn;
TLS static size_t ir_big_bytes;
TLS static char ir_big_fn[128];

void ir_mem_reset(void) {
  ir_fn_bytes = ir_big_bytes = 0;
  ir_big_fn[0] = '\0';
}

void ir_mem_merge(const char *fn, size_t bytes) {
  if (bytes <= ir_big_bytes)
    return;
  ir_big_bytes = bytes;
  snprintf(ir_big_fn, sizeof ir_big_fn, "%s", fn);
}

void ir_mem_biggest(const char **fn, size_t *bytes) {
  *fn = ir_big_fn;
  *bytes = ir_big_bytes;
}

// 0 にしない確保（すぐに全部を書くもの: ir_grow の写す部分）
void *ir_alloc_nz(size_t sz) {
  sz = (sz + 15) & ~(size_t)15;
  ir_fn_bytes += sz;
  if (sz > (size_t)(ir_bump_end - ir_bump)) {
    if (sz >= 4096)
      return ir_alloc_raw(sz);
    if (ir_pool_next == ir_npool) {
      ir_chunk_size = ir_chunk_size ? ir_chunk_size * 2 : 8192;
      if (ir_chunk_size > (1 << 20))
        ir_chunk_size = 1 << 20;
      if (ir_npool == ir_cappool) {
        ir_cappool = ir_cappool ? ir_cappool * 2 : 16;
        ir_pool = realloc(ir_pool, sizeof(char *) * ir_cappool);
        ir_pool_size = realloc(ir_pool_size, sizeof(size_t) * ir_cappool);
      }
      ir_pool[ir_npool] = malloc(ir_chunk_size);
      ir_pool_size[ir_npool++] = ir_chunk_size;
    }
    ir_bump = ir_pool[ir_pool_next];
    ir_bump_end = ir_bump + ir_pool_size[ir_pool_next++];
  }
  void *p = ir_bump;
  ir_bump += sz;
  return p;
}

// 広げた配列の、前の中身を写す部分は 0 にしない（新しい部分だけ 0 に。2026-11-16）
void *ir_grow(void *p, int *cap, int need, size_t elem) {
  if (need <= *cap)
    return p;
  int n = *cap ? *cap * 2 : 4;
  while (n < need)
    n *= 2;
  char *q = ir_alloc_nz(elem * n);
  size_t old = p ? elem * *cap : 0;
  if (old)
    memcpy(q, p, old);
  memset(q + old, 0, elem * n - old);
  *cap = n;
  return q;
}

// 何度もコンパイルするとき（libslimcc.c）に、前回の状態を消す
void ir_free_all(void) {
  if (ir_fn_bytes > ir_big_bytes) {
    ir_big_bytes = ir_fn_bytes;
    snprintf(ir_big_fn, sizeof ir_big_fn, "%s", ir_cur_fn ? ir_cur_fn : "?");
  }
  ir_fn_bytes = 0;
  for (int i = 0; i < ir_nallocs; i++)
    free(ir_allocs[i]);
  free(ir_allocs);
  ir_allocs = NULL;
  ir_nallocs = ir_capallocs = 0;
  ir_bump = ir_bump_end = NULL;
  ir_ibump = ir_ibump_end = NULL;
  ir_pool_next = 0;           // 塊は次の関数で使い回す
  ir_ssa_vars = (IrSet){0};
}

//
// ブロックと命令
//
IrBlock *ir_new_block(void) {
  // キャッシュラインの境界にそろえる
  IrBlock *bb = (IrBlock *)(((uintptr_t)ir_alloc_nz(sizeof(IrBlock) + 48) + 63) & ~(uintptr_t)63);
  memset(bb, 0, sizeof(IrBlock));
  bb->succ = bb->succ_buf;
  bb->id = ir_nblocks;
  ir_blocks = ir_grow(ir_blocks, &ir_capblocks, ir_nblocks + 1, sizeof(IrBlock *));
  ir_blocks[ir_nblocks++] = bb;
  return bb;
}

// 片付けていない置き換え（repl）があるか（2026-11-27。ir_fixup・ir_cleanup が片付けて消す。簡約と CSE の後は、
// これがあるときだけ ir_fixup で関数全体をたどる）
TLS bool ir_repl_pending;
TLS bool ir_sr_changed;   // ir_strength_reduce が置き換えた

// 今作っている命令のソースの位置（ir_expr・ir_stmt が節の字句から入れる。opt_line_info のとき）
TLS int ir_line_cur, ir_file_cur;
_Static_assert(sizeof(IrInst) % 64 == 0, "IrInst should be a whole number of cache lines");

static IrInst *ir_new_mem(void) {
  if (ir_ibump == ir_ibump_end) {
    // 塊の切り出し（ir_alloc_nz）から取る。4096 バイトより小さくして、関数をまたいで使い回す塊から切り出させる
    enum { N = (4096 - 64) / sizeof(IrInst) };
    char *p = ir_alloc_nz(N * sizeof(IrInst) + 48);
    ir_ibump = (char *)(((uintptr_t)p + 63) & ~(uintptr_t)63);
    ir_ibump_end = ir_ibump + N * sizeof(IrInst);
  }
  IrInst *in = (IrInst *)ir_ibump;
  ir_ibump += sizeof(IrInst);
  memset(in, 0, sizeof(IrInst));
  return in;
}

IrInst *ir_new(IrOp op) {
  IrInst *in = ir_new_mem();
  in->op = op;
  in->id = ir_nvals++;
  in->line = ir_line_cur;
  in->file = ir_file_cur;
  return in;
}

void ir_append(IrBlock *bb, IrInst *in) {
  in->bb = bb;
  in->prev = bb->last;
  if (bb->last)
    bb->last->next = in;
  else
    bb->first = in;
  bb->last = in;
}

// phi はブロックの先頭に置く
void ir_prepend(IrBlock *bb, IrInst *in) {
  in->bb = bb;
  in->next = bb->first;
  if (bb->first)
    bb->first->prev = in;
  else
    bb->last = in;
  bb->first = in;
}

void ir_insert_before(IrInst *pos, IrInst *in) {
  IrBlock *bb = pos->bb;
  in->bb = bb;
  in->next = pos;
  in->prev = pos->prev;
  if (pos->prev)
    pos->prev->next = in;
  else
    bb->first = in;
  pos->prev = in;
}

// 今のブロックに命令を足す。終わったブロック（return などの後）なら、到達しない新しいブロックに置く
IrInst *ir_emit(IrInst *in) {
  if (ir_is_term(ir_cur->last)) {
    ir_cur = ir_new_block();
    ir_cur->sealed = true;
  }
  ir_append(ir_cur, in);
  return in;
}

void ir_jump(IrBlock *to) {
  if (ir_is_term(ir_cur->last))
    return; // 到達しない
  IrInst *in = ir_new(IR_BR);
  ir_append(ir_cur, in);
  ir_cur->succ[0] = to;
  ir_cur->nsucc = 1;
  ir_add_pred(to, ir_cur);
}

void ir_branch(IrInst *cond, IrBlock *t, IrBlock *f) {
  if (ir_is_term(ir_cur->last))
    return;
  IrInst *in = ir_new(IR_CBR);
  in->a = cond;
  ir_append(ir_cur, in);
  ir_cur->succ[0] = t;
  ir_cur->succ[1] = f;
  ir_cur->nsucc = 2;
  ir_add_pred(t, ir_cur);
  ir_add_pred(f, ir_cur);
}

IrInst *ir_ext(IrInst *a, int size, bool sign) {
  if (size >= 8)
    return a;
  IrInst *in = ir_un(IR_EXT, a);
  in->size = size;
  in->sign = sign;
  return in;
}
