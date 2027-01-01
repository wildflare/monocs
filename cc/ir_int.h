// 中間表現（SSA）を使うコード生成（ir_*.c）の中だけの宣言
//
// 関数ごとに AST を基本ブロックの並び（制御フローグラフ）と SSA 形式の命令にし、
// 線形走査でレジスタを割り当てて AArch64 の命令を出す（ir_emit*.c）。
// 扱えない機能（long double、可変長引数の関数、スタックで渡す引数、計算型の goto、asm goto など）を
// 含む関数は、ir_gen_fn が false を返し、今までのコード生成（gen_fn_code）が出力する。
// 既定で使う（-fno-slimcc-ir で使わない）。扱えない理由は、環境変数 SLIMCC_IR_WHY を設定すると表示する。
//
// 出典: Braun et al., "Simple and Efficient Construction of Static Single Assignment Form"（CC 2013）、
//       Poletto and Sarkar, "Linear Scan Register Allocation"（TOPLAS 1999）、AAPCS64
//
// 値の表し方: 整数とポインタの値は、すべて 64 ビットのレジスタに、C の型に合わせて符号拡張・
// ゼロ拡張した形で持つ（_Bool は 0 か 1）。演算の結果は、型の幅に合わせて拡張し直す。
// こうすると、割り算・シフト・比較を 64 ビットの命令で正しく行える。
//
// ターゲット: AArch64 のことは ir_a64.h（レジスタの組・呼び出し規約・即値）と ir_emit*.c（命令を出す）、
// 命令の並べ替えは sched_*.c（Cortex-A53）。ほかの ir_*.c に残っている AArch64 の前提（w レジスタの印 low32・番地の形・
// csel・ccmp・tbz を前提にした変形など）は docs/slimcc-codegen.md の「ターゲットに依存するところ」。
//
// フレーム（x29 から下）: [x29 - 8k] 退避したレジスタ、その下にメモリに置く局所変数、逃がした値
//
// 作る:      ir_gen.c（全体の流れ）、ir_core.c（ブロックと命令）、ir_ssa.c（SSA と局所変数）、ir_mem.c（番地・読み書き）、
//            ir_arith.c（変換と演算）、ir_call.c（呼び出し・インライン展開）、ir_libc.c（小さな memcpy・memset・memcmp）、ir_expr.c（式・条件）、ir_stmt.c（文）、
//            ir_vec*.c（ループのベクトル化）、ir_switch.c、ir_loop.c（ループの反転・展開）、ir_idiom.c（memset・memcpy に）、ir_unroll_full.c（小さなループを全部開く）、ir_asm.c（インラインアセンブリ）
// 最適化:    ir_cleanup.c（片付け）、ir_simplify.c（簡約）、ir_range.c（値の範囲・平方根）、ir_div.c（定数の割り算）、ir_cse.c（支配木・共通の式）、ir_width.c（32 ビットの値・番地の形）、
//            ir_loadelim.c・ir_loadpre.c（読み出しの除去）、ir_mem2reg.c、ir_literal.c（構造体の複合リテラル）、ir_ifcvt.c（csel・ccmp）、ir_rotate.c（while (*p) の反転）、ir_fsm.c（状態機械の switch を飛ばす）、ir_strength.c、ir_licm.c、
//            ir_hoist.c・ir_presched.c（小数の計算の並べ替え）
// 割り当て:  ir_outssa.c（SSA を抜ける）、ir_live.c（生存区間）、ir_regalloc.c（線形走査）、ir_coalesce.c（写しでつながる値をまとめる）、ir_layout.c（ブロックの並び）、ir_a64.c（レジスタの組と規約）
// 出力:      ir_rec.c（命令の記録）、ir_aop.c（オペランド）、ir_emit.c（補助）、ir_emit_inst.c・ir_emit_int.c・ir_emit_vec.c・ir_emit_call.c（命令ごと）、
//            ir_fuse.c（まとめる印）、ir_dispatch.c（表引きの switch に戻る分岐を写しに）、ir_emit_fn.c（フレーム）、sched_*.c（命令の並べ替え）
//
// レジスタ（値のレジスタの番号）
//   x9〜x15    値（関数の呼び出しをまたがないもの）
//   x19〜x28   値（呼び出しをまたぐもの、またがないもの）。使ったものは入口で退避する（ir_save_regs）
//   x0〜x7     引数・戻り値。x0〜x7 を作業用に使う命令のない関数では値にも（ir_low_ok。呼び出しをまたがないもの）。
//              x0 は番号 0 が「なし」なので IR_X0（63）で表し、出力のときに 0 にする（ir_phys）
//   x16, x17   作業用（スタックに逃がした値の出し入れ、アドレス計算、並列の写しの輪を切る）
//   x8         構造体の戻り値の領域・割り算の余りの作業用
//   x29, x30   フレームポインタ、リンクレジスタ
//   浮動小数点は 32 + 番号（v16〜v29 は呼び出し元保存、v8〜v15 は呼び出し先保存（下位 64 ビット）、
//   v0〜v7 は引数・戻り値、v30・v31 は作業用）
#pragma once

#include "gen_int.h"
#include <setjmp.h>

// 命令の並べ替え（sched_*.c）
#define SCH_FIXED_BEGIN "\x01"
#define SCH_FIXED_END "\x02"
#define SCH_FREE_LABEL "\x03"   // 次の行のラベルはどこからも飛んでこない（区切りにしない）

#include "ir_inst.h"

typedef struct {
  Node *node;       // ループ・switch の節点（break・continue の parent_loop）
  IrBlock *brk, *cont;
} IrLoop;

typedef struct {
  Obj *var;
  int ofs;          // x29 からのオフセット（負）
} IrSlot;

// ポインタの集合（開番地法）
typedef struct {
  void **keys;
  int cap, n;
} IrSet;

typedef struct {
  Node *label;      // ND_LABEL、ND_CASE、ND_DEFAULT の節点
  IrBlock *bb;
  bool defined;     // ND_LABEL の文を通った
} IrLabel;

// インライン展開の文脈（return の行き先と結果の変数、ラベルの範囲）
typedef struct {
  Obj *fn;
  IrBlock *exit;
  Obj *result;
  int label_base;
  int rtn_ofs;      // 構造体の戻り値の場所（呼び出しの rtn_buf の slot。2026-11-21）
} IrInline;

#define IR_INLINE_DEPTH 4
#define IR_INLINE_SIZE_ALWAYS 150 // always_inline の関数

// 扱えない（関数全体を今までのコード生成に任せる）。SLIMCC_IR_WHY を設定すると、理由の行を表示する
#define ir_unsupported() (ir_bail_line = __LINE__, longjmp(ir_bail, 1))

// ループの展開（2 回分。2026-11-15）: for (...; V op E; V += s) の形（V は SSA の符号つきの整数、
// s は 0 でない定数、op は s > 0 なら < か <=（E op V なら > か >=）、s < 0 なら逆）で、本体が V・E を
// 書き換えず、2 か所に出してよい小さなもののとき。
//   前: V op E でなければ抜ける → 次の分（V + s）op E なら本体・V += s・本体・V += s を回し、
//   回すたびに後ろで（V + s）op E を調べる。成り立たなくなったら、V op E なら本体を 1 回して抜ける。
// 符号つきなので V + s があふれるのは元のプログラムでも未定義動作。それ以外では（V + s）op E が
// 成り立てば V op E も成り立つ（s と op の向きが同じ）ので、本体を実行する回数は元と同じ。
// 符号なしはあふれが決まっている（回り込む）ので展開しない。
typedef struct {
  Obj *var;       // V
  Obj *bound;     // E が変数ならその変数（定数なら NULL）
  int64_t step;   // s
  bool full;        // 全部開く（ir_unroll_full.c）: 本体の中のループも、全部開けるならよい
} IrUnroll;

typedef struct {
  IrBlock *head;
  bool *in;        // ブロックの番号 → ループの中か
  int size;
} IrLoopInfo;

#define IR_SET_WORDS(n) (((n) + 63) / 64)

// x0〜x7 を作業用に使う命令のない関数では、x0〜x7 も使う（ir_low_ok）。x0 は番号 0 が「なし」なので、
// 値のレジスタの番号では IR_X0（63）で表し、出力のときに 0 にする（ir_phys。2026-11-27）
#define IR_X0 63
#define AO_NONE ((AOp){0})
#define E0(mn) ir_insn(mn, 0, AO_NONE, AO_NONE, AO_NONE, AO_NONE)
#define E1(mn, a) ir_insn(mn, 1, a, AO_NONE, AO_NONE, AO_NONE)
#define E2(mn, a, b) ir_insn(mn, 2, a, b, AO_NONE, AO_NONE)
#define E3(mn, a, b, c) ir_insn(mn, 3, a, b, c, AO_NONE)
#define E4(mn, a, b, c, d) ir_insn(mn, 4, a, b, c, d)

// ir_core.c
extern const int cc_inverse[CC_NUM];
extern TLS jmp_buf ir_bail;
extern TLS IrBlock **ir_blocks;
extern TLS int ir_nblocks, ir_capblocks;
extern TLS IrBlock *ir_cur;
extern TLS int ir_nvals;
extern TLS IrLoop *ir_loops;
extern TLS int ir_nloops, ir_caploops;
extern TLS bool ir_has_labelval;  // &&label か goto *p がある
extern TLS IrBlock *ir_dispatch;  // goto *p を集める振り分けのブロック
extern TLS Node **ir_lbl_lists;  // ブロックの local_labels（番号を付ける）
extern TLS int ir_nlbl_lists, ir_caplbl_lists;
extern TLS int64_t ir_lbl_lo, ir_lbl_hi;  // この関数で付けた .L.jmp の番号の範囲
extern TLS IrLabel *ir_labels;
extern TLS int ir_nlabels, ir_caplabels;
extern TLS IrSlot *ir_slots;
extern TLS int ir_nslots, ir_capslots;
extern TLS int ir_frame;  // 局所変数と逃がした値に使った量（x29 から下）
extern TLS bool ir_contract_early;
extern TLS bool ir_has_ld4;
extern TLS bool ir_has_alloca;  // __builtin_alloca を使う（インライン展開しない）
extern TLS bool ir_stk_params;  // スタックで渡された引数がある（フレームを省かない。[x29 + 16] から読む）
extern TLS IrSet ir_ssa_vars;  // SSA にする変数
extern TLS Obj *ir_fn;
extern TLS IrInst *ir_null_val;  // ND_NULL_EXPR の値（複合代入の左辺の今の値）
extern TLS IrInst *ir_rtn_ptr;  // 大きな構造体を返す関数: 呼び出し元が x8 で渡した領域
extern TLS bool ir_has_asm;
extern TLS IrInline ir_inlines[IR_INLINE_DEPTH];

// ir_report.c（-fopt-info。出すコードには影響しない）
void ir_report_reset(void);
void ir_report_flush(void);
void ir_report_plain(Obj *fn, const char *why);
void ir_report_skip(Token *tok, int what);
__attribute__((format(printf, 3, 4))) void ir_report(Token *tok, int what, const char *fmt, ...);
void ir_report_noinline(Node *node, int limit);
extern TLS int ir_ninlines;
extern TLS Obj **ir_inlined;  // この関数に展開した関数（出力から参照する）
extern TLS int ir_ninlined, ir_capinlined;
extern TLS int ir_bail_line;
extern TLS int *ir_dup_rng;  // [始め, 終わり) の値の番号の組
extern TLS int ir_ndup, ir_capdup;
extern TLS IrRec *ir_recs_keep;
extern TLS int ir_capkeep;
extern TLS const IrRec **frag_order_keep;
extern TLS int capfrag_keep;
extern TLS const char *ir_cur_fn;
extern TLS bool ir_repl_pending;
extern TLS bool ir_sr_changed;  // ir_strength_reduce が置き換えた
extern TLS int ir_line_cur, ir_file_cur;
bool ir_set_has(IrSet *s, void *p);
void ir_set_add(IrSet *s, void *p);
void ir_pool_forget(void);
// 中間表現の塊（手伝うコアのものを、次のまとまりまで覚えておく。gen_jobs.c）
typedef struct {
  char **pool;
  size_t *size;
  int n, cap;
  size_t chunk;
  IrRec *recs;
  int caprecs;
  const IrRec **order;
  int caporder;
} IrPool;
void ir_pool_save(IrPool *p);
void ir_pool_load(const IrPool *p);
void *ir_alloc_nz(size_t sz);
void *ir_grow(void *p, int *cap, int need, size_t elem);
void ir_free_all(void);
IrBlock *ir_new_block(void);
IrInst *ir_new(IrOp op);
void ir_append(IrBlock *bb, IrInst *in);
void ir_prepend(IrBlock *bb, IrInst *in);
void ir_insert_before(IrInst *pos, IrInst *in);
IrInst *ir_emit(IrInst *in);
void ir_jump(IrBlock *to);
void ir_branch(IrInst *cond, IrBlock *t, IrBlock *f);
IrInst *ir_ext(IrInst *a, int size, bool sign);

// ir_ssa.c
void ir_slot_reset(void);
extern TLS int64_t ir_slot_gen;
extern TLS bool ir_has_div;    // この関数に割り算・余りがある（ir_div_const）
extern TLS int ir_div_extra;   // ir_div_const で増えた命令の数
extern TLS bool ir_has_fsqrt;  // この関数で IR_FSQRT を作った（ir_mark_sqrt）
void ir_write_var(Obj *var, IrBlock *bb, IrInst *val);
IrInst *ir_read_var(Obj *var, IrBlock *bb);
void ir_seal(IrBlock *bb);
IrInst *ir_normalize(IrInst *v, Type *ty);
void ir_slot_at(Obj *var, int ofs);
int ir_slot(Obj *var);
int ir_call_stk(Node *node);
void ir_scan_addr(Node *node, IrSet *pinned);
void ir_collect_vars(Scope *sc, IrSet *pinned);

// ir_mem.c
IrInst *ir_addr(Node *node);
IrInst *ir_load(IrInst *addr, Type *ty);
IrInst *ir_store(IrInst *addr, IrInst *val, Type *ty);
IrInst *ir_tag_member(IrInst *mem, Node *lv);
IrInst *ir_bitfield_load(Node *node, IrInst *addr);
IrInst *ir_bitfield_store(Node *node, IrInst *addr, IrInst *val);
IrInst *ir_read_lvalue(Node *lv, IrInst **addr);
void ir_write_lvalue(Node *lv, IrInst *addr, IrInst *val);

// ir_arith.c
IrInst *ir_cast(IrInst *v, Type *from, Type *to);
IrInst *ir_binary(NodeKind kind, IrInst *l, IrInst *r, Type *opty, Type *resty);
bool ir_is_binary(NodeKind k);
IrInst *ir_update(NodeKind kind, Type *ty, Node *rhs, IrInst *cur);
IrInst *ir_fp_contract(Node *node);
uint64_t ir_fp_recip(uint64_t bits, int size);
IrInst *ir_simplify_fp(IrInst *in);
int ir_math_kind(Obj *fn);
IrInst *ir_div_exact(IrInst *n, uint64_t c);
void ir_fuse_fma(void);
bool ir_fp_contract_match(Node *node, IrOp *op, Node *n[3]);

// ir_call.c
IrInst *ir_funcall(Node *node);
IrInst *ir_cond_value(Node *node);
IrInst *ir_va_arg(Node *node);
bool ir_ckd_ok(Node *node);
IrInst *ir_ckd_arith(Node *node);

// ir_libc.c
IrInst *ir_libc_inline(Node *node);
IrInst *ir_memcmp_differs(Node *node);

// ir_expr.c
IrInst *ir_expr(Node *node);
void ir_cond(Node *node, IrBlock *t, IrBlock *f);

// ir_stmt.c
void ir_add_succ(IrBlock *bb, IrBlock *s);
void ir_finish_dispatch(void);
IrBlock *ir_label_block(Node *label);
void ir_stmt(Node *node);

// ir_asm.c
void ir_asm(Node *node);

// ir_switch.c
void ir_switch(Node *node);

// ir_loop.c
Node *ir_strip_cast(Node *n);
bool ir_const_node(Node *n, int64_t *v);
bool ir_dup_ok(Node *n, int *count);
bool ir_loop_step(Node *inc, Obj **var, int64_t *step);
bool ir_unroll_ok(Node *node, IrUnroll *u);
bool ir_unroll_div(Node *node, bool first);
bool ir_unroll_body_ok(Node *n, IrUnroll *u, int *count);
void ir_unroll_copy(Node *node, IrBlock *brk, IrBlock *next);
void ir_unroll_for(Node *node, IrUnroll *u);

// ir_unroll_full.c
bool ir_full_ok(Node *node, int *trips, int *size);
bool ir_unroll_full(Node *node);

// ir_idiom.c
bool ir_loop_idiom(Node *node);

// ir_vec.c
bool ir_vectorize(Node *node);

// ir_cleanup.c
void ir_remove(IrInst *in);
void ir_cleanup(void);
bool ir_merge_blocks(void);
void ir_count_uses(void);
void ir_fixup(void);

// ir_range.c
bool ir_fits(IrInst *v, int bits, bool sign);
void ir_mark_sqrt(void);

// ir_simplify.c
int ir_log2(int64_t v);
bool ir_match_ror(IrInst *in);
void ir_simplify_all(void);

// ir_cse.c
extern TLS IrBlock **ir_rpo;
extern TLS int ir_nrpo;
void ir_dominators(void);
bool ir_dominates(IrBlock *a, IrBlock *b);
bool ir_cse_candidate(IrInst *in);
void ir_cse(bool *only);  // only があれば、印の付いた値を使う計算だけを見る
bool ir_cse_fp(void);
bool ir_is_pure(IrInst *in);
void ir_dce(void);

// ir_bytes.c
bool ir_join_bytes(void);

// ir_width.c
void ir_mark_low32(void);
void ir_fold_addresses(void);
void ir_fold_lo12(void);
void ir_drop_ext32(void);
void ir_fold_subs(void);
void ir_remove_edge(IrBlock *pred, IrBlock *bb);
bool ir_fold_branches(void);

// ir_loadelim.c
bool ir_distinct_vars(IrInst *x, IrInst *y);
bool ir_may_alias(IrInst *x, IrInst *y);
bool ir_may_clobber(IrInst *x, IrInst *y);
bool ir_nonneg(IrInst *v);
bool *ir_load_elim(void);  // まとめた読み出しがあれば、残したほうの値の印（番号で引く）。なければ NULL

// ir_loadpre.c
bool ir_load_pre(void);

// ir_div.c
void ir_div_const(void);

// ir_mem2reg.c
bool ir_mem2reg(void);
void ir_drop_frame(void);

// ir_rotate.c
bool ir_rotate_mem_loops(void);

// ir_dispatch.c（表引きの switch に戻る分岐を、振り分けの写しに）
extern TLS bool *ir_dispatch_to;
void ir_mark_dispatch(bool *ref);
bool ir_emit_dispatch(IrBlock *to);
void ir_emit_swtab(IrInst *in, IrBlock *bb, bool copy);     // ir_emit_inst.c

// ir_fsm.c
bool ir_thread_states(void);

// ir_literal.c
bool ir_sink_literals(void);

// ir_ifcvt.c
bool ir_if_convert(void);
bool ir_ccmp_chain(void);

// ir_licm.c
void ir_licm(void);

// ir_strength.c
void ir_strength_reduce(IrLoopInfo *L, IrBlock *pre);

// ir_outssa.c
void ir_out_of_ssa(void);
void ir_hoist_edge_copies(void);
void ir_place_edge_copies(void);
void ir_drop_empty_blocks(void);

// ir_live.c
extern TLS IrInst **ir_vals;  // 番号 → 値
extern TLS IrBlock **ir_order;
extern TLS int ir_norder;
extern TLS int ir_nmain;  // 並びのうち、出口（.rtn）より前に出すブロックの数。後ろは、戻らない道（ir_move_cold）
extern TLS bool *ir_fused;  // 番号 → 条件分岐とまとめた比較
extern TLS int *ir_live_ids;
extern TLS int ir_nlive;
void ir_liveness(void);
void ir_intervals(void);
bool ir_covers(IrInst *v, int pos);
int ir_next_intersection(IrInst *v, IrInst *cur);

// ir_regalloc.c
int64_t *ir_spill_weights(const int *depth);
void ir_linear_scan(const int *web, const int *depth, int64_t *wt);
// ir_fpfix.c
void ir_keep_fp_args(void);
bool *ir_hot_blocks(void);
int *ir_loop_depths(void);
void ir_index_sxtw(void);
void ir_sink_steps(void);

// ir_presched.c
bool ps_fixed(IrInst *in);
IrInst *ps_operand(IrInst *in, int k);
int ps_noperands(IrInst *in);
void ir_presched(void);
bool ir_fp_block(IrBlock *bb);

// ir_hoist.c
void ir_hoist_joins(void);
void ir_hoist_after_div(void);

// ir_coalesce.c
void ir_allocate(void);

// ir_layout.c
void ir_make_order(void);

// ir_gen.c
bool ir_gen_fn(Obj *fn);

// ir_a64.c
extern TLS bool ir_reg_used[64];
uint8_t *ir_fixed_hints(void);
bool ir_low_ok(bool *no67);
bool ir_low_fp_ok(void);
int ir_mul_shape(int64_t c, int *k, int *m, bool *dummy);
bool ir_imm_operand(IrInst *user, IrInst *v);
int ir_select_cset(IrInst *in);

// ir_rec.c
extern TLS int64_t ir_label_base;
extern TLS IrRec *ir_recs;
extern TLS int ir_nrecs, ir_caprecs;
extern TLS bool ir_rec_on;  // emit_out が記録に足す（gen_core.c）
extern TLS char *ir_rtext, *ir_rtext_end;
extern TLS char *ir_rpart;  // 改行で終わっていない行の続き
extern TLS int ir_rpart_len, ir_rpart_cap;
extern TLS int ir_rec_line, ir_rec_file;
extern TLS char *ir_side_buf;
extern TLS int ir_ntbz;  // この関数で出した tbz・tbnz の数
char *ir_rec_store(const char *s, int len);
void ir_rec_reserve(void);
void ir_rec_text(const char *s, size_t n);
void ir_rec_take_side(void);
void ir_relax_tbz(void);
void ir_pair_stores(void);
void ir_rec_write(FILE *out);

// ir_aop.c
const char *ao_name(AOp o);
int ao_putd(char *b, int64_t v);
int ir_rec_print(char *b, const IrRec *r);

// ir_emit.c
extern TLS AOp ir_fbase;  // 土台（ir_fbase_on のとき）
extern TLS bool ir_fbase_on;
extern TLS int64_t ir_fbase_frame;  // 土台は x29 - これ
extern TLS int64_t ir_sp_adj;  // 土台が sp のとき、今 sp を下げている量
extern TLS bool ir_sched_on;  // ir_emit_fn が出力を取り込んでいる
void ir_insn(const char *mn, int nop, AOp a, AOp b, AOp c, AOp d);
void ir_mov_imm(AOp reg, int64_t v);
void ir_add_imm(AOp dst, AOp src, int64_t val);
extern TLS int ir_small_frame;     // 小さなフレームの大きさ（x29・x30 の 16 バイトも含む。0 なら x29 が頭の形）
extern TLS bool ir_ret_here;       // 出口が ret だけか、ldp と ret だけ（その場で戻ってよい。ir_emit_ret）
int64_t ir_fofs(int64_t ofs);      // フレームの場所の番号 → 今の x29 からの位置
AOp ir_fmem(int64_t ofs, int sz, AOp scratch);
void ir_e_symaddr(AOp reg, Obj *var);
void ir_e_page(AOp reg, IrInst *v);
static inline bool ir_page_addr(IrInst *v) { return v->op == IR_GADDR && v->page; }
void ir_call_sym(Obj *fn);
AOp ir_srcA(IrInst *v, AOp scratch);
AOp ir_base_srcA(IrInst *v, AOp scratch);
void ir_par_move(int n, const int *dst, IrInst *const *src, const bool *imm, bool fp);
AOp ir_fsrcA(IrInst *v, int scratch);
void ir_emit_extA(AOp d, AOp s, int size, bool sign);
int ir_label(char *buf, IrBlock *bb);
void ir_emit_inst(IrInst *in, IrBlock *bb, IrBlock *next_bb);
IrBlock *ir_fallthrough(int i);
bool ir_emits_nothing(IrInst *in);
IrBlock *ir_thread(IrBlock *b);

// ir_emit_call.c
void ir_emit_call(IrInst *in);
void ir_emit_alloca(IrInst *in);
void ir_emit_memzero(IrInst *in);
void ir_emit_cas(IrInst *in);
void ir_emit_xchg(IrInst *in);
void ir_emit_memcpy(IrInst *in);
void ir_emit_asm(IrInst *in);
void ir_emit_asmout(IrInst *in);
void ir_emit_param_struct(IrInst *in);
void ir_emit_ret(IrInst *in);

// ir_emit_int.c
void ir_emit_binary(IrInst *in);
void ir_emit_rem(IrInst *in);
void ir_emit_muladd(IrInst *in);
void ir_emit_bswap(IrInst *in);
void ir_emit_ext(IrInst *in);
void ir_emit_cmp(IrInst *in);
void ir_emit_select(IrInst *in);

// ir_emit_vec.c
AOp ir_varr(AOp r, const char *arr);
void ir_emit_vec(IrInst *in);
void ir_emit_vld(IrInst *in);
void ir_emit_vst(IrInst *in);

// ir_emit_inst.c
void ir_emit_inst1(IrInst *in, IrBlock *bb, IrBlock *next_bb);

// ir_fuse.c
int ir_tbz_bit(IrInst *c);
void ir_fold_shifted(void);
void ir_mark_muladd(void);
void ir_mark_fused(void);

// ir_emit_fn.c
void ir_rec_abort(void);
void ir_emit_fn(Obj *fn);

// sched_model.c
extern TLS void (*sch_rec)(const IrRec *r);
void sch_lines(const IrRec *recs, int nrec, FILE *out);

#include "ir_inline.h"
#include "ir_a64.h"
