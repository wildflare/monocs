// コード生成（codegen.c・gen_*.c）の中だけの宣言
//
//   codegen.c       全体の流れ（変数・関数を順に出力する）
//   gen_core.c      出力、後埋め、シンボル、即値とアドレスの命令
//   gen_copy.c      メモリのコピーとゼロクリア、レジスタの部分的な読み書き
//   gen_stack.c     一時スタック（式の途中の値）
//   gen_abi.c       呼び出し規約（AAPCS64）
//   gen_load.c      値の読み込みと書き込み、ビットフィールド
//   gen_addr.c      アドレス
//   gen_cast.c      型変換
//   gen_cond.c      比較と条件分岐
//   gen_arith.c     算術演算
//   gen_call.c      関数呼び出し、可変長引数、alloca
//   gen_atomic.c    原子的な操作
//   gen_expr.c      式
//   gen_stmt.c      文、defer
//   gen_asm.c       インラインアセンブリ
//   gen_data.c      データの出力
//   gen_fn.c        関数（フレーム、レジスタを割り当てる変数選び）
//   gen_debug.c     変数の表（run -g）
//   ir_*.c          中間表現（SSA）を使うコード生成（既定。ir_int.h）
//
// slimcc-a64: AArch64 向けのコード生成（GNU as のアセンブリを出力する）
//
// x86-64 版（third_party/slimcc/codegen.c）の構成（一時スタック、関数呼び出しの準備、
// データの出力など）を引き継ぎ、命令と呼び出し規約を AArch64 に置き換えた。
// 出典: Arm Architecture Reference Manual for A-profile（A64 命令）
//       Procedure Call Standard for the Arm 64-bit Architecture（AAPCS64）
//
// レジスタの使い方
//   x0 / w0     整数・ポインタの値（アキュムレータ）。4 バイト以下の型は w0 で扱い、
//               1・2 バイトの型は 32 ビットに符号拡張・ゼロ拡張しておく。上位 32 ビットは不定
//   v0          浮動小数点の値（float は s0、double は d0、long double は q0）
//   x1, v1      二項演算で一時スタックから戻した値など
//   x2〜x7      命令列の中の作業用（関数呼び出しの引数を並べている間を除く）
//   x8          構造体を返すときの、戻り値の領域のアドレス（AAPCS64 の間接結果レジスタ）
//   x9〜x15     一時スタック（式の途中の値）。足りないときや呼び出しをまたぐときはフレームに退避
//   v16〜v23    浮動小数点の一時スタック
//   x16, x17    アドレス計算・メモリコピーの作業用
//   x19         局所変数の境界が 16 を超える関数での、局所変数の基準
//   x20         _BitInt の作業バッファ（BUF）の基準
//   x29, x30    フレームポインタ、リンクレジスタ
//
// フレーム（x29 から下）
//   [x29 + 16 ...]   スタックで渡された引数
//   [x29, x29 + 16)  呼び出し元の x29、x30
//   [x29 - 16, x29)  呼び出し元の x19、x20（常に保存する）
//   その下           局所変数、一時スタックの退避先、BUF（一番下）
#pragma once

#include "slimcc.h"

#define GP_MAX 8
#define FP_MAX 8
#define STRBUF_SZ 192

// レジスタ割り当て（局所変数を x21〜x28、d8〜d15 に置く）。
// 関数ごとに、出力を捨てる「下見」のコード生成（reg_analysis）で、アドレスやメモリが必要な変数
// （reg_pinned）と、使われた回数（reg_weight。ループの中ほど重い）を調べてから、本番を生成する
#define REG_FP_BASE 100

typedef enum {
  SL_GP,
  SL_FP,
  SL_ST,
} SlotKind;

typedef struct {
  SlotKind kind;
  int gp_depth;
  int fp_depth;
  int st_depth;
  int st_ofs;
  const char *push_reg;
  long loc;
} Slot;

typedef struct {
  Slot *data;
  int32_t capacity;
  int32_t depth;
} SlotStack;

struct FuncObj {
  FuncObj *next;
  char *buf;
  size_t buflen;
  Obj **refs;
  int32_t ref_cnt;
  int32_t ref_capacity;
};

#define Printsts(str) fprintf(output_file, "\t" str)
#define Printssn(str) fprintf(output_file, str "\n")
#define Printstn(str) emit_out("\t" str "\n")
#define Printf(str, ...) emit_out(str, __VA_ARGS__)
#define Printfsn(str, ...) emit_out(str "\n", __VA_ARGS__)
#define Printftn(str, ...) emit_out("\t" str "\n", __VA_ARGS__)

typedef enum {
  AC_GP,  // 汎用レジスタ（整数、ポインタ、16 バイト以下の構造体、128 ビット以下の _BitInt）
  AC_FP,  // SIMD レジスタ 1 本（float、double、long double）
  AC_HFA, // 同じ浮動小数点型のメンバー 1〜4 個からなる構造体（HFA）。メンバーごとに 1 本
  AC_REF, // コピーへのポインタで渡す（16 バイトを超える構造体、128 ビットを超える _BitInt）
} ArgClass;

typedef struct {
  ArgClass cls;
  int nreg;      // 使うレジスタの数
  int elem_sz;   // AC_HFA のメンバーの大きさ（4、8、16）
  bool align16;  // 汎用レジスタを偶数番から使う・スタックで 16 バイト境界に置く
} ArgInfo;

// アドレッシングモード: [base, #ofs] か [base, index, lsl #shift]（index が w なら sxtw）
typedef struct {
  const char *base;
  int64_t ofs;
  const char *index;
  int shift;
  char buf[2][8];
} Addr;

// va_list: { void *__stack; void *__gr_top; void *__vr_top; int __gr_offs; int __vr_offs; }
#define VA_STACK 0
#define VA_GR_TOP 8
#define VA_VR_TOP 16
#define VA_GR_OFFS 24
#define VA_VR_OFFS 28

// オペランドの評価結果（出力のアドレス、入力の値）は、パーサーの段階で用意した一時変数に置き、
// asm の直前にレジスタへ読み込む。asm の後で出力のレジスタを書き戻す。
// 対応する制約: r、w、m（Q など）、即値（i、n、I〜N）、Z、g、X、数字（出力との対応）、=、+、&
// 対応する修飾子: %w %x %s %d %q %h %b %c %a %l、%[name]、%=、%%
#define ASM_FP_BASE 32

// gen_core.c
extern TLS FILE *output_file;
extern const char *const xreg[];
extern const char *const wreg[];
extern const char x29[];
extern TLS Obj *codegen_fn;
extern TLS bool reg_analysis;
extern TLS bool reg_disable;  // この関数では割り当てない（setjmp を呼ぶなど）
extern TLS int loop_depth;
extern TLS const char *lvar_ptr;
extern TLS int va_gr_top_ofs;  // 可変長引数: 汎用レジスタの保存領域の終わり（lvar_ptr からの位置）
extern TLS int va_vr_top_ofs;  // 可変長引数: SIMD レジスタの保存領域の終わり
extern TLS int va_gp_named;
extern TLS int va_fp_named;
extern TLS int va_stack_ofs;  // 可変長引数: スタックの最初の可変長引数（x29 からの位置）
extern TLS int vla_base_ofs;
extern TLS int rtn_ptr_ofs;
extern TLS int lvar_stk_sz;
extern TLS int peak_stk_usage;
extern TLS int tmpbuf_sz;
extern TLS int64_t rtn_label;
extern TLS HashMap *ext_refs;
extern TLS bool *debug_file_used;
extern TLS int *debug_file_id;
extern TLS StringArray debug_files;
extern TLS SlotStack tmp_stack;
extern TLS int64_t label_count;
int emit_out(const char *fmt, ...);
long resrvln(void);
FMTCHK(1, 3) void insrtln(const char *fmt, long loc, ...);
void capture_begin(void);
void insert_captured(long loc);
void push_ref(Obj *var);
const char *gen_symbol(Obj *var);
bool use_direct(Obj *var);
void capture_abort(void);
FILE *text_open(char **buf, size_t *len);
void text_close(FILE *f);
// gen_jobs.c・codegen.c
void emit_text(Obj *fn);
bool emit_abort(void);
FuncObj *emitted_take(void);
void emitted_give(FuncObj *p);
void gen_begin(Obj *fn);
bool gen_ready(Obj *fn);
int job_count(void);
void job_reset(void);
const char *w_of(const char *x);
void mov_imm(const char *reg, int64_t v);
void add_imm(const char *dst, const char *src, int64_t val);
const char *mem_op(char *buf, int64_t ofs, const char *base, int sz, const char *scratch);
void cmp_imm(const char *reg, int64_t val);
const char *ld_ins(int sz, bool is_unsigned);
const char *st_ins(int sz);
const char *freg(int n, int sz);

// gen_copy.c
void gen_mem_copy(const char *src, const char *dst, int64_t sz);
void gen_mem_zero(const char *dst, int64_t sz);
void load_gp_exact(const char *reg, const char *base, int64_t ofs, int sz);
void store_gp_exact(const char *reg, const char *base, int64_t ofs, int sz);

// gen_stack.c
void gen_push(void);
void push_from(const char *reg);
const char *pop_inreg(const char *fallback);
void gen_pop(const char *dest);
void gen_pushf(void);
int popf_inreg(int fallback);
void gen_popf(int dest);
void push_bitint(int sz);
int pop_bitint(int sz);
void push_by_ty(Type *ty);
void pop_by_ty(Type *ty);

// gen_abi.c
extern TLS HashMap bitint_fn_map;
ArgInfo gen_classify(Type *ty);
int calling_convention(Obj *var, int *gp_count, int *fp_count);
void gen_bitint_builtin_call2(const char *fn);
void gen_bitint_builtin_call(NodeKind kind);

// gen_load.c
void load_fval(Node *node);
void load_bitint_val(Type *ty, BitBuf *buf);
void load_s(Type *ty, int64_t ofs, const char *base);
void store_s(Type *ty, int64_t ofs, const char *base);
void gen_bitfield_load(Node *node);
void gen_bitfield_store(Node *node, bool is_void);

// gen_addr.c
void gen_addr(Node *node);
bool is_direct_local(Node *node);
const char *var_reg_name(Obj *var, int sz);
void load_local(Obj *var, Type *ty);
void set_var_reg(const char *dst_w, const char *dst_x, Type *ty, const char *src_x);
void store_local(Obj *var, Type *ty);
bool is_simple_gp_operand(Node *node);
void load_simple_gp(const char *reg, Node *node);
bool is_imm12_operand(Node *node, int64_t *val);
bool addr_nocode(Node *node, Addr *a);
void gen_load_addr(Node *node, Addr *a, int access);
void load_addr(Node *node, Addr *a);
void gen_load(Node *node);
void gen_store(Node *node, bool is_void);
void gen_cmp_zero(Node *node, NodeKind kind);

// gen_cast.c
void gen_cast(Node *node);

// gen_cond.c
bool is_cmp(Node *node);
bool is_int_arith(Node *node);
bool is_fp_arith(Node *node);
const char *cmp_cc(NodeKind kind, bool is_unsigned);
const char *fcmp_cc(NodeKind kind);
Node *bool_expr_opt(Node *node, bool *flip, bool *is_void);
const char *gen_lhs_operand(Node *lhs, int sz, char *buf);
void gen_cond(Node *node, bool jump_cond, const char *jump_label);
void gen_logical(Node *node, bool flip);

// gen_arith.c
void gen_fp_arith(Node *node);
void gen_f128_arith(Node *node);
void gen_bitint_arith(Node *node);
void gen_gp_arith(Node *node);

// gen_call.c
bool is_setjmp_call(Node *fn);
void gen_funcall(Node *node);
void copy_ret_buffer(Obj *var);
void copy_struct_reg(void);
void gen_va_start(void);
void gen_va_arg(Node *node);
void builtin_alloca(Node *node);

// gen_stmt.c
extern TLS int lm_file;
void gen_defr(Node *node);
void line_mark(Token *tok);
void print_loc(Token *tok);
bool gen_reachable_stmt(Node *node);
void gen_stmt_naked(Node *node);
void gen_stmt(Node *node);

// gen_atomic.c
const char *ldaxr_ins(int sz);
const char *stlxr_ins(int sz);
void gen_cas(Node *node);
void gen_exch(Node *node, bool is_void);

// gen_expr.c
void gen_expr(Node *node);
void gen_void_expr(Node *node);

// gen_asm.c
extern TLS AsmParam *asm_ops[64];
extern TLS int asm_ops_cnt;
extern TLS int asm_labels_start;
extern TLS int64_t asm_goto_tramp;
int asm_reg_no(const char *name, Token *tok);
void asm_clobbers(Node *node, bool clobber[64]);
void asm_body(Node *node, int64_t uniq);
void gen_asm(Node *node);

// gen_data.c
int get_lvar_align(Scope *scp, int32_t align);
int assign_lvar_offsets(Scope *sc, int bottom);
void emit_symbol2(Obj *var, const char *name, const char *vis);
void emit_data(Obj *var);
void emit_cdtor(const char *sec, uint16_t priority, const char *fn_name);

// gen_fn.c
void gen_fn_code(Obj *fn);
void reg_select(Obj *fn);

// gen_debug.c
void emit_var_table(Obj *fn, const char *fn_name);
void emit_global_var_table(Obj *prog);

static inline void note_var_use(Obj *var) {
  if (!reg_analysis)
    return;
  int d = loop_depth < 4 ? loop_depth : 4;
  var->reg_weight += (int64_t)1 << (3 * d);
}

static inline void pin_var(Obj *var) {
  if (reg_analysis)
    var->reg_pinned = true;
  else if (var->reg)
    internal_error();
}

static inline const char *asm_name(Obj *var) {
  return var->asm_name ? var->asm_name : var->name;
}

static inline int get_align(Obj *var) {
  if (var->alt_align)
    return var->alt_align;
  if (var->ty->kind == TY_ARRAY && var->ty->size >= 16)
    return MAX(16, var->ty->align);
  return var->ty->align;
}

static inline int64_t count(void) {
  return label_count++;
}

static inline void name_labels(Node *n) {
  for (; n; n = n->lbl.next)
    n->lbl.id = count();
}

static inline int tmpbuf(int sz) {
  tmpbuf_sz = MAX(tmpbuf_sz, align_to(sz, 16));
  return 0;
}

static inline bool is_gp_ty(Type *ty) {
  return is_integer(ty) || ty->kind == TY_PTR || ty->kind == TY_NULLPTR;
}

static inline bool is_scalar(Type *ty) {
  return is_gp_ty(ty) || is_flonum(ty) || ty->kind == TY_BITINT;
}

static inline bool has_defr(Node *node) {
  return node->dfr_from != node->dfr_dest;
}

static inline bool is_plain_asm(Node *node) {
  return !node->gasm.outputs &&
         !node->gasm.inputs &&
         !node->gasm.clobbers &&
         !node->gasm.labels;
}

static inline bool is_direct_fncall(Node *fn_expr) {
  return fn_expr->kind == ND_VAR && fn_expr->m.var->ty->kind == TY_FUNC;
}

static inline int32_t ovf_headroom(Type *ty, NodeKind kind) {
  int32_t bits = bit_size(ty);

  if (kind == ND_MUL)
    return bits * 2 + ty->is_unsigned;
  return bits + 1 + ty->is_unsigned;
}

static inline int64_t write_size(Type *ty) {
  if (ty->is_flexible && ty->origin)
    return ty->origin->size;
  return ty->size;
}

// 型の大きさに合わせたレジスタ名（4 バイト以下は w）
static inline const char *gp_of(const char *x, int sz) {
  return sz <= 4 ? w_of(x) : x;
}

static inline void clobber_all_regs(void) {
  for (int i = 0; i < tmp_stack.depth; i++)
    tmp_stack.data[i].kind = SL_ST;
}

static inline bool is_mem_rtn(Type *ty) {
  if (ty->kind == TY_VOID)
    return false;
  return gen_classify(ty).cls == AC_REF;
}

static inline void gen_libcall(const char *fn) {
  Printftn("bl %s", fn);
  clobber_all_regs();
}

static inline void load_val(Type *ty, int64_t val) {
  mov_imm(ty->size == 8 ? "x0" : "w0", val);
}

static inline bool is_plain_access(Node *node) {
  Type *ty = node->ty;
  if (!is_scalar(ty) || is_bitfield(node) || (ty->qual & Q_ATOMIC) || ty->kind == TY_BITINT)
    return false;
  return ty->size == 1 || ty->size == 2 || ty->size == 4 || ty->size == 8;
}

static inline void gen_var_assign(Obj *var, Node *expr) {
  Node var_node = {.kind = ND_VAR, .m.var = var, .tok = expr->tok};
  Node node = {.kind = ND_ASSIGN, .m.lhs = &var_node, .m.rhs = expr, .tok = expr->tok};
  add_type(&node);
  gen_void_expr(&node);
}

static inline void gen_expr_null_lhs(NodeKind kind, Type *ty, Node *rhs) {
  Node null = {.kind = ND_NULL_EXPR, .ty = ty, .tok = rhs->tok};
  Node expr = {.kind = kind, .m.lhs = &null, .m.rhs = rhs, .tok = rhs->tok};
  add_type(&expr);
  gen_expr(new_cast(&expr, ty));
}

static inline void gen_cast_to_bitint(int32_t width, Node *node) {
  Node expr = *node;
  gen_expr(new_cast(&expr, new_bitint(width, node->tok)));
}

// return: [x0] にある構造体を、呼び出し元が x8 で渡した領域にコピーする
static inline void copy_struct_mem(void) {
  Type *ty = codegen_fn->ty->return_ty;
  char buf[STRBUF_SZ];
  Printftn("ldr x2, %s", mem_op(buf, -rtn_ptr_ofs, lvar_ptr, 8, "x17"));
  gen_mem_copy("x0", "x2", ty->size);
  Printstn("mov x0, x2");
}

static inline void emit_symbol(Obj *var, const char *name) {
  emit_symbol2(var, name, var->visibility ? var->visibility : opt_visibility);
}
