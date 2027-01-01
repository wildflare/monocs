// 構文解析（parse*.c）の中だけの宣言
//
//   parse.c            ファイル全体（大域の宣言）と始めと終わり
//   parse_scope.c      スコープ、名前の登録と検索、近い名前の案内
//   parse_node.c       節を作る、型の変換
//   parse_attr.c       __attribute__・[[...]]・#pragma pack
//   parse_declspec.c   宣言の型の指定
//   parse_declarator.c 宣言子（ポインタ・配列・関数）と型の名前
//   parse_enum.c       enum と typeof
//   parse_struct.c     struct・union とメンバーの参照
//   parse_decl.c       局所の宣言、可変長配列
//   parse_init.c       初期化子を読む
//   parse_initdata.c   初期化子から、定数のデータと代入を作る
//   parse_stmt.c       文
//   parse_asm.c        asm
//   parse_label.c      ラベルと goto
//   parse_eval.c       整数の定数式
//   parse_const.c      定数かを調べる、定数の値を取り出す
//   parse_evalfp.c     浮動小数点と _BitInt の定数式
//   parse_expr.c       代入・条件・二項演算
//   parse_unary.c      単項・後置の演算と関数呼び出し
//   parse_primary.c    一次式、_Generic、複合リテラル
//   parse_builtin.c    組み込み関数（__builtin_…）
//   parse_func.c       関数の定義と宣言、typedef
//   parse_complex.c    _Complex
//   omp*.c             OpenMP（omp_int.h）、qpu_*.c は target のループを GPU に（qpu_int.h）
#pragma once

#include "slimcc.h"

typedef struct {
  Obj *var;
  Type *type_def;
  EnumVal *enum_val;
} VarScope;

typedef enum {
  SC_NONE = 0,
  SC_AUTO = 1,
  SC_CONSTEXPR = 1 << 1,
  SC_EXTERN = 1 << 2,
  SC_REGISTER = 1 << 3,
  SC_STATIC = 1 << 4,
  SC_THREAD = 1 << 5,
  SC_TYPEDEF = 1 << 6,
  SC_ALL = (1 << 7) - 1,
  SC_INLINE = 1 << 7,
} StorageClass;

typedef struct {
  Node *typeof_vm_expr;
  StorageClass strg : 16;
  bool is_weak;
  bool is_packed;
  bool is_common;
  bool is_nocommon;
  bool is_gnu_inline;
  bool is_always_inline;
  bool is_noinline;
  bool is_naked;
  bool is_noreturn;
  bool is_returns_twice;
  bool is_used;
  bool is_ctor;
  bool is_dtor;
  uint16_t ctor_prior;
  uint16_t dtor_prior;
  Obj *cleanup_fn;
  char *alias;
  char *section;
  char *visibility;
  Token *mode;      // __attribute__((mode(…))) の前に書いたもの（型の前）
  int align;
} VarAttr;

typedef struct Initializer Initializer;

struct Initializer {
  Type *ty;

  enum {
    INIT_NONE = 0,
    INIT_FLEX,
    INIT_FLEX_NESTED,
    INIT_COPY,
    INIT_LIST,
    INIT_STR_ARRAY,
    INIT_EXPR,
    INIT_TOK,
    INIT_NUM_SEQ
  } kind;

  bool is_root;
  bool has_copy;

  ANON_UNION_START
  Token *tok;
  Node *expr;

  struct {
    Initializer *data;
    int32_t cnt;
    int32_t union_idx;
  } list;

  struct {
    Obj *var;
    Initializer *init;
  } cpy;

  struct {
    Token *start;
    int32_t len;
  } numseq;
  ANON_UNION_END
};

struct LocalLabel {
  LocalLabel *next;
  Token *name;
  Node *label;
};

typedef enum {
  EV_CONST,     // constant expression
  EV_LABEL,     // relocation label
  EV_AGGREGATE, // struct/union/array
} EvalKind;

typedef enum {
  EV_ARRAY = 1,
  EV_VOLATILE = 1 << 1,
  EV_ATOMIC = 1 << 2,
  EV_CONSTEXPR = 1 << 3,
} EvalVarSpec;

typedef struct {
  EvalKind kind;
  Node *label;
  Obj *var;
  int deref_cnt;
  EvalVarSpec vspec;
} EvalContext;

typedef struct JumpContext JumpContext;

struct JumpContext {
  JumpContext *next;
  DeferStmt *dfr_lvl;
  Token *dfr_ctx;
  Token *labels;
  Node *node;
};

typedef struct {
  int32_t *data;
  int32_t capacity;
  int32_t cnt;
} PackStack;

typedef struct FuncContext FuncContext;

struct FuncContext {
  Obj *fn;
  Obj *fnname;
  Node *gotos;
  Node *labels;
  DeferStmt *defr;
  bool use_vla;
  bool dont_dealloc_vla;
  bool is_static_init_context;
  Token *defr_ctx;
  HashMap strlits;   // この関数の中の文字列リテラル（string_literal_var）
};

// 近い名前を選ぶ。打った名前の長さの 3 分の 1 まで（少なくとも 1）の違いで、いちばん近いもの
typedef struct {
  const char *name;
  int len;
  int dist;
} NameGuess;

// 属性の付いていない字句がほとんどなので、関数を呼ぶ前に並びがあるかを見る
#define DeclAttr(Fn, ...)                      \
  do {                                         \
    if (name) {                                \
      if (name->attr_next)                     \
        Fn(name, TK_ATTR, __VA_ARGS__);        \
      if (name->next->attr_next)               \
        Fn(name->next, TK_BATTR, __VA_ARGS__); \
    }                                          \
    if (tok->attr_next)                        \
      Fn(tok, TK_ATTR, __VA_ARGS__);           \
  } while (0)

extern TLS Obj *globals;
extern TLS Scope *scope;

// parse_scope.c
extern TLS JumpContext *jump_ctx;
extern TLS PackStack pack_stk;
extern TLS Obj globals_head;
extern TLS Scope file_scope;
extern TLS HashMap symbols;
extern TLS Obj *empty_name;  // __func__ を関数の外で使ったときの空文字列
extern TLS int64_t anon_gvar_id;  // .L.gv.N の番号
extern TLS int lvar_cnt;           // 局所変数の番号（Obj の id）
extern TLS int64_t static_lvar_id;  // .L.pv.N などの番号
extern TLS FuncContext *fnctx;
extern TLS HashMap file_strlits;  // 関数の外の文字列リテラル（string_literal_var）
extern TLS bool *eval_recover;
extern TLS bool eval_strict;
extern TLS bool find_var_past_base;  // find_var が、関数のいちばん外のスコープより外で見つけた（OpenMP の切り出し）
bool leave_scope(void);
Node *leave_stmt_scope(DeferStmt *defr, Node *stmt_node);
Scope *base_scope(void);
NameGuess guess_var(Token *tok, bool want_fn);
const char *header_of(Token *tok);
NORETURN void error_no_member(Token *tok, Type *ty);
VarScope *find_var(Token *tok);
Type *find_tag(Token *tok);
bool is_vm_ty(Type *ty);
void push_var_name2(const char *key, int keylen, Token *tok, Obj *var);
void push_var_name(Token *name, Obj *var);
void push_gvar_name(Token *name, Obj *var);
Obj *new_param(char *name, Type *ty);
void note_call(Node *fn);
Obj *new_gvar(char *name, Type *ty);
Obj *new_static_lvar(Type *ty);
Obj *new_anon_gvar(Type *ty);
Obj *string_literal_var(Token *tok);

// parse_node.c
Node *cond_cast(Node *expr);

// parse_init.c
void initializer(Token **rest, Token *tok, Initializer *init, Obj *var);

// parse_attr.c
DeferStmt *new_defr(DeferKind kind);
Type *find_typedef(Token *tok);
void assembler_name(Token **rest, Token *tok, Obj *var);
bool comma_list(Token **rest, Token **tok_rest, TokenKind end, bool skip_comma);
bool braced_list(Token **rest, Token **tok_rest, bool skip_comma);
void pragma_pack(Token **rest, Token *tok);
void attr_aligned(Token *loc, TokenKind kind, int *align);
void bool_attr(Token *loc, TokenKind kind, const char *name, bool *b);
Type *mode_attr(Token *name, Token *tok, VarAttr *attr, Type *ty);
void tyspec_attr(Token *tok, VarAttr *attr, TokenKind kind);
void symbol_attr(Token *name, Token *tok, VarAttr *attr, Obj *var);
void func_attr(Token *name, Token *tok, VarAttr *attr, Obj *fn);
void cleanup_attr(Token *name, Token *tok, VarAttr *attr, Obj *var);

// parse_declspec.c
Type *declspec(Token **rest, Token *tok, VarAttr *attr, StorageClass ctx);
Type *qual_constexpr(Type *ty, VarAttr *attr, Token *tok);

// parse_declarator.c
Type *param_declarator(Type *basety, Type *ty, Token *tok, bool is_fndef);
Type *declarator2(Token **rest, Token *tok, Type *ty, Token **name_tok);
void declarator3(Type *basety, Type *ty, bool let_star, bool is_fndef);

// parse_enum.c
Type *enum_specifier(Token **rest, Token *tok);
Type *typeof_specifier(Token **rest, Token *tok, VarAttr *attr);

// parse_decl.c
Node *vla_size(Type *ty, Token *tok);
Node *omp_vla_len(Obj *len, Token *tok);    // omp_outline.c
Node *calc_vla(Type *ty, Token *tok);
Node *cond_declaration(Token **rest, Token *tok, TokenKind stopper, int clause);
Node *declaration(Token **rest, Token *tok);

// parse_initdata.c
Node *lvar_initializer(Token **rest, Token *tok, Obj *var, bool try_promote);
uint64_t read_buf(char *buf, int sz);
long_double_t read_double_buf(char *buf, Type *ty);
void gvar_initializer(Token **rest, Token *tok, Obj *var);
void constexpr_initializer(Token **rest, Token *tok, Obj *init_var, Obj *var);

// parse_stmt.c
bool is_typename_paren2(Token **rest, Token *tok, Type **ty, VarAttr *attr);
void eval_static_assert(Token **rest, Token *tok);
Node *stmt(Token **rest, Token *tok, Token *label_list);
Node *compound_stmt2(Token **rest, Token *tok, NodeKind kind);
Node *expression(Token **rest, Token *tok);

// parse_asm.c
Node *asm_stmt(Token **rest, Token *tok);

// parse_label.c
void push_goto(Node *node);
void resolve_gotos(Node *fn_body);
Node *resolve_local_gotos(void);

// parse_eval.c
int64_t eval_error2(Node *node, const char *fmt, ...);
bool eval_non_var_ofs(Node *node, int64_t *ofs);
Obj *eval_var(Node *node, int *ofs, bool let_volatile);
char *eval_constexpr_data(Node *node);
int64_t eval2(Node *node, EvalContext *ctx);

// parse_const.c
bool int_or_trunc_bitint(Node **node, bool chk_narrow);
bool is_const_bitint(Node *node, BitBuf **result);
bool is_const_bitint_strict(Node *node, BitBuf **result);
int64_t const_expr2(Token **rest, Token *tok, Type **ty);

// parse_evalfp.c
long_double_t eval_fp_cast(long_double_t fval, Type *ty);
long_double_t eval_double(Node *node);
BitBuf *eval_bitint(Node *node);

// parse_expr.c
Node *atomic_builtin_op(Token **rest, Token *tok, bool return_old);
Node *arith_assign_addsub(NodeKind kind, Node *lhs, Node *rhs, Token *tok);
Node *new_inc_dec(Node *lhs, Token *tok, int addend);
void chk_assignable(Node *node);
Node *assign(Token **rest, Token *tok);
Node *conditional(Token **rest, Token *tok);
Node *new_add(Node *lhs, Node *rhs, Token *tok);

// parse_unary.c
Node *unary(Token **rest, Token *tok);
Node *postfix(Node *node, Token **rest, Token *tok);

// parse_struct.c
Type *struct_union_decl(Token **rest, Token *tok, TypeKind kind);
Member *get_struct_member(Type *ty, Token *tok);
Node *struct_ref(Node *node, Token *tok);

// parse_primary.c
Node *compound_literal(Token **rest, Token *tok);
Node *primary(Token **rest, Token *tok);

// parse_builtin.c
Node *builtin_functions(Token **rest, Token *tok);

// parse_func.c
Node *parse_typedef(Token **rest, Token *tok, Type *basety, VarAttr *attr);
void func_definition(Token **rest, Token *tok, Obj *fn, Type *ty);
Obj *func_prototype_implicit(Token *name);
Obj *func_prototype(Token *tok, Token *name, Type *ty, VarAttr *attr, bool is_def);
void func_exportness(Obj *fn, VarAttr *attr, bool is_def);

// parse.c
void global_declaration(Token **rest, Token *tok, Type *basety, VarAttr *attr);

// parse_complex.c
Node *cx_convert(Node *expr, Type *ty);
Node *cx_imag_literal(Node *num);
Node *cx_real_imag(Node *e, bool im, Token *tok);
Node *cx_builtin_complex(Token **rest, Token *tok);
Node *cx_arith_assign(NodeKind kind, Node *lhs, Node *rhs, Token *tok);
void cx_write_const(Node *node, char *buf, Type *ty);

// （ほか）
int qpu_asm(const char *src, uint32_t **out, char *err, size_t errlen);

static inline bool is_const_context(void) {
  return fnctx ? fnctx->is_static_init_context : !scope->parent;
}

static inline void enter_scope(void) {
  Scope *sc = arena_calloc(&ast_arena, sizeof(Scope));
  sc->parent = scope;
  sc->sibling_next = scope->children;
  scope = scope->children = sc;
}

static inline void enter_isolated_scope(void) {
  Scope *sc = arena_calloc(&ast_arena, sizeof(Scope));
  sc->parent = scope;
  scope = sc;
}

static inline void enter_fn_scope(Type *fn_ty) {
  enter_isolated_scope();
  scope->is_fn_base = true;
  fn_ty->scopes = scope;
}

static inline void enter_tmp_scope(void) {
  enter_scope();
  scope->is_temporary = true;
}

static inline DeferStmt *enter_stmt_scope(void) {
  enter_scope();
  scope->is_stmt = true;
  return fnctx->defr;
}

static inline Scope *decl_scope(void) {
  Scope *sc = scope;
  while (sc->is_temporary || (sc->is_stmt && opt_std < STD_C99))
    sc = sc->parent;
  return sc;
}

static inline int param_count(Type *ty) {
  int n = 0;
  for (Obj *p = ty->param_list; p; p = p->param_next)
    n++;
  return n;
}

static inline Type *find_tag_in_scope(Token *tok) {
  return hashmap_get2h(&decl_scope()->tags, tok->loc, tok->len, tok_hash(tok));
}

static inline void push_tag_scope(Token *tag, Type *ty) {
  tag->is_live = true;
  ty->tag = tag;
  hashmap_put2(&decl_scope()->tags, tag->loc, tag->len, ty);
}

static inline bool less_eq(Type *ty, int64_t lhs, int64_t rhs) {
  if (ty->is_unsigned && ty->size == 8)
    return (uint64_t)lhs <= rhs;
  return lhs <= rhs;
}

static inline bool equal_substr(const char *loc, size_t len, const char *op) {
  return strlen(op) == len && !memcmp(loc, op, len);
}

static inline Node *new_binary(NodeKind kind, Node *lhs, Node *rhs, Token *tok) {
  Node *node = new_node(kind, tok);
  node->m.lhs = lhs;
  node->m.rhs = rhs;
  return node;
}

static inline Node *new_unary(NodeKind kind, Node *expr, Token *tok) {
  Node *node = new_node(kind, tok);
  node->m.lhs = expr;
  return node;
}

static inline Node *new_num(int64_t val, Token *tok) {
  Node *node = new_node(ND_NUM, tok);
  node->num.val = val;
  return node;
}

static inline Node *new_size_t(int64_t val, Token *tok) {
  Node *node = new_node(ND_NUM, tok);
  node->num.val = val;
  node->ty = ty_size_t;
  return node;
}

static inline Node *new_boolean(bool val, Token *tok) {
  Node *node = new_node(ND_NUM, tok);
  node->num.val = val;
  node->ty = ty_bool;
  return node;
}

static inline Node *new_label(NodeKind kind, Token *tok) {
  Node *node = new_node(kind, tok);
  node->dfr_from = fnctx->defr;
  scope->has_label = true;
  return node;
}

static inline Node *new_unknown(Type *ty, Token *tok) {
  Node *node = new_node(ND_UNKNOWN, tok);
  node->ty = ty;
  return node;
}

static inline void free_initializers(Initializer *init) {
  if (init->kind == INIT_LIST && init->list.cnt) {
    for (int i = 0; i < init->list.cnt; i++)
      free_initializers(&init->list.data[i]);
    free(init->list.data);
  }
}

static inline Obj *alloc_ast_var(Type *ty) {
  Obj *var = arena_calloc(&ast_arena, sizeof(Obj));
  var->ty = ty;
  return var;
}

static inline Obj *new_lvar2(Type *ty, Scope *sc) {
  gen_par_check();
  Obj *var = alloc_ast_var(ty);
  var->id = ++lvar_cnt;
  var->kind = OBJ_LOCAL;
  var->next = sc->locals;
  var->loop = jump_ctx ? jump_ctx->node : NULL;
  sc->locals = var;
  return var;
}

static inline char *get_ident(Arena *arena, Token *tok) {
  if (tok->kind != TK_IDENT)
    error_tok(tok, "expected an identifier");
  return arena_copy_string(arena, tok->loc, tok->len);
}

static inline Token *ident_tok(Token **rest, Token *tok) {
  if (tok->kind != TK_IDENT)
    error_tok(tok, "expected an identifier");
  *rest = tok->next;
  return tok;
}

static inline Token *str_tok(Token **rest, Token *tok) {
  if (tok->kind != TK_STR)
    error_tok(tok, "expected string literal");
  *rest = tok->next;
  return tok;
}

static inline void chain_expr(Node **lhs, Node *rhs) {
  if (rhs)
    *lhs = !*lhs ? rhs : new_binary(ND_CHAIN, *lhs, rhs, rhs->tok);
}

static inline void mem_attr(Token *name, Token *tok, VarAttr *attr, Member *mem) {
  mem->is_packed |= attr->is_packed;
  DeclAttr(bool_attr, "packed", &mem->is_packed);
}

static inline void aligned_attr(Token *name, Token *tok, VarAttr *attr, int *align) {
  DeclAttr(attr_aligned, align);
  *align = MAX(*align, attr->align);
}

static inline void chk_vardecl(Type *ty, Token *name, Token *tok) {
  if (!name)
    error_tok(tok, "variable name omitted");
  if (ty->kind == TY_VOID)
    error_tok(tok, "variable declared void");
}

static inline void chk_inline(VarAttr *attr, Token *tok) {
  if (attr->strg & SC_INLINE)
    error_tok(tok, "only function declarations can be 'inline'");
}

static inline void chk_local_tls(VarAttr *attr, Token *tok) {
  if (attr->strg & SC_THREAD)
    error_tok(tok, "thread local cannot be local");
}

static inline Type *declarator(Token **rest, Token *tok, Type *basety, Token **name_tok) {
  Type *ty = declarator2(rest, tok, basety, name_tok);
  declarator3(basety, ty, false, false);
  return ty;
}

static inline Type *typename2(Token **rest, Token *tok, VarAttr *attr) {
  Type *ty = declspec(&tok, tok, attr, SC_NONE);
  return declarator(rest, tok, ty, NULL);
}

static inline Type *typename(Token **rest, Token *tok) {
  return typename2(rest, tok, &(VarAttr){0});
}

static inline Node *vla_count(Type *ty, Token *tok) {
  if (!ty->vla_len_expr)
    return new_size_t(ty->array_len, tok);
  if (ty->vla_len_val)
    return omp_vla_len(ty->vla_len_val, tok);
  return ty->vla_len_expr;
}

static inline Node *ptr_base_size(Type *ty, Token *tok) {
  if (ty->base->kind == TY_VLA)
    return vla_size(ty->base, tok);
  if (ty->base->size < 0)
    error_tok(tok, "pointer has incomplete type");
  return new_size_t(ty->base->size, tok);
}

static inline Node *calc_vla2(Type *ty, Token *tok, VarAttr *attr) {
  Node *n = attr->typeof_vm_expr;
  chain_expr(&n, calc_vla(ty, tok));
  return n;
}

static inline void chk_incomplete(Type *ty, Token *tok) {
  if (ty->size < 0)
    error_tok(tok, "variable has incomplete type");
}

static inline Node *constexpr_lvar_init(Obj *init_var, Obj *var, Token *tok) {
  return new_binary(ND_ASSIGN, new_var_node(var, tok), new_var_node(init_var, tok), tok);
}

static inline bool is_type_kw(TokenKind kind) {
  return kind >= TK_TYPEKW && kind < TK_TYPEKW_END;
}

static inline bool is_typename(Token *tok) {
  return is_type_kw(tok->kind) || find_typedef(tok);
}

static inline bool is_typename_paren(Token **rest, Token *tok, Type **ty, VarAttr *attr) {
  if (tok->kind == TK_LPAREN && is_typename(tok->next))
    return is_typename_paren2(rest, tok->next, ty, attr);
  return false;
}

static inline LocalLabel *find_local_label(Scope *sc, Token *tok) {
  for (LocalLabel *ll = sc->labels; ll; ll = ll->next)
    if (equal_tok(ll->name, tok))
      return ll;
  return NULL;
}

static inline Node *compound_stmt(Token **rest, Token *tok, NodeKind kind) {
  enter_scope();
  return compound_stmt2(rest, tok, kind);
}

static inline int64_t eval_error(Node *node) {
  return eval_error2(node, "not a compile-time constant");
}

static inline bool is_static_const_var(Obj *var) {
  return var->constexpr_data ||
         (var->init_data && !var->is_weak && is_const_var(var) && !eval_strict);
}

static inline int64_t eval(Node *node) {
  return eval2(node, &(EvalContext){.kind = EV_CONST});
}

static inline int64_t align_expr(Token **rest, Token *tok) {
  int64_t val = const_expr2(rest, tok, NULL);
  if (!is_pow_of_two(val))
    error_tok(tok, "alignment not power of two");
  return val;
}

static inline void clean_bitint(BitBuf *val, Type *ty) {
  if (ty->bit_cnt % 64)
    eval_bitint_sign_ext(ty->bit_cnt, val, ty->size * 8, ty->is_unsigned);
}

static inline Node *nonvoid_ptr(Token **rest, Token *tok) {
  Node *node = assign(rest, tok);
  ptr_convert(&node);
  if (!node->ty->base || node->ty->base->kind == TY_VOID)
    error_tok(tok, "expected pointer to non-void type");
  return node;
}
