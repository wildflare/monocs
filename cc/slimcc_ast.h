// 構文木（Node・Obj・Scope など）と構文解析（parse_*.c）。slimcc.h が読む（単独では使わない）
#pragma once

//
// parse.c
//

typedef enum {
  OBJ_GLOBAL = 0,
  OBJ_TLS,
  OBJ_LOCAL,
  OBJ_INDIR,
} ObjKind;

typedef struct Obj Obj;
struct Obj {
  Obj *next;
  char *name;
  Type *ty;
  ObjKind kind;
  bool is_live;
  bool is_used;
  bool is_compound_lit;
  bool is_string_lit;
  int alt_align;
  int id;           // 局所変数の番号（ファイルの中で 1 から。ir_ssa.c の ir_slot の表を引く。中間表現が作ったものは 0）

  // Local variable
  Node *loop;       // 本体の中で宣言されたループ（いちばん内側。なければ NULL。ir_vec_plan.c）
  int ofs;
  const char *ptr;
  Obj *param_next;
  bool pass_by_stack;
  bool is_zero_sized_arg;
  int stack_offset;
  // AArch64: gen_abi.c の calling_convention が決める引数の渡し方
  bool pass_by_ref; // 16 バイトを超える構造体などを、コピーへのポインタで渡す
  int arg_reg;      // レジスタで渡すとき、最初のレジスタ番号（x または v）。スタックなら -1
  // codegen.c のレジスタ割り当て: 置いたレジスタ（x21〜x28 なら 21〜28、d8〜d15 なら 108〜115）。0 はメモリ
  int reg;
  bool reg_pinned;    // アドレスやメモリが必要（レジスタに置けない）
  int64_t reg_weight; // 使われた回数（ループの中ほど重い）
  Node *arg_expr;
  Obj *vptr;

  // Global variable or function
  bool is_definition;
  bool is_static;
  bool is_weak;
  bool is_static_lvar;
  Obj *static_lvars;
  char *alias_name;
  char *visibility;
  char *asm_name;

  // Global variable
  bool is_common;
  bool is_nocommon;
  char *section_name;
  char *init_data;
  Relocation *rel;

  // constexpr variable
  char *constexpr_data;

  // Function
  bool export_fn;
  bool is_gnu_inline;
  bool is_always_inline;
  bool is_noinline;
  bool is_naked;
  bool is_noreturn;
  bool returns_twice;
  bool dont_reuse_stk;
  bool dealloc_vla;
  bool is_ctor;
  bool is_dtor;
  uint16_t ctor_prior;
  uint16_t dtor_prior;
  Node *body;
  FuncObj *output; // backend defined output object
  // 中間表現のコード生成（ir_*.c）: 生成できた関数の大きさ（命令の数）と、インライン展開してよいか
  bool ir_inlinable;
  bool ir_leaf;       // 呼び出しはない（ループはあってもよい）
  bool ir_once;       // 1 回だけの大きめの展開（IR_INLINE_SIZE_ONCE）を、もうした（once_caller を作る間だけ読み書きする）
  bool ir_simple;     // 中間表現に関数の呼び出しもループもない（ir_inline_limit）
  int ir_size;
  // 読む側が決める（どのコアがいつ作っても、出すコードが同じになるように。docs/slimcc-compile-speed.md の 14）
  _Atomic bool gen_done;  // 作り終えた（ほかのコアが、上の ir_* と本体を見てよい）
  bool gen_big;       // 構文木が大きく、展開するはずがない（作り終わるのを待たずに決める）
  int gen_seq;        // 読み終えた順の番号（1 から。0 は本体がないか、まだ読んでいない）
  Obj *once_caller;   // 定義より後ろで、ループの中から初めて直接呼んだ関数（1 回だけの大きめの展開は、この中でだけ）
  Obj **callees;      // 直接呼ぶ関数（重なりうる）
  int ncallees, capcallees;
  Obj *last_caller;   // 最後に callees に入れた関数（同じものを何度も入れないため）
};

struct Relocation {
  Relocation *next;
  int offset;
  Node *label;
  Obj *var;
  int64_t addend;
};

typedef enum {
  DF_VLA_DEALLOC,
  DF_CLEANUP_FN,
  DF_DEFER_STMT,
} DeferKind;

typedef struct DeferStmt DeferStmt;
struct DeferStmt {
  DeferKind kind;
  DeferStmt *next;
  Obj *vla;
  Node *cleanup_fn;
  Node *stmt;
};

typedef enum {
  ASMOP_NULL = 0,
  ASMOP_NUM,
  ASMOP_SYMBOLIC,
  ASMOP_MEM,
  ASMOP_REG,
  ASMOP_FLAG,
} AsmOpKind;

typedef struct AsmParam AsmParam;
struct AsmParam {
  AsmParam *next;
  AsmOpKind kind;
  Token *name;
  Token *constraint;
  AsmParam *match;
  Node *arg;
  Obj *ptr;
  Obj *var;
  int64_t val;
  int reg;
  bool is_early_clobber;
  // AArch64
  bool is_fp_reg;    // SIMD レジスタ（w 制約）
  bool use_zero_reg; // 値が 0 の即値を、ゼロレジスタ（xzr/wzr）として渡す（Z 制約）
  bool is_inout;     // + 制約（入出力）
};

// AST node
typedef enum {
  ND_NULL_STMT,
  ND_NULL_EXPR, // Do nothing
  ND_ADD,       // +
  ND_SUB,       // -
  ND_MUL,       // *
  ND_DIV,       // /
  ND_POS,       // unary +
  ND_NEG,       // unary -
  ND_REM,       // %
  ND_BITAND,    // &
  ND_BITOR,     // |
  ND_BITXOR,    // ^
  ND_SHL,       // <<
  ND_SHR,       // >>
  ND_SAR,       // arithmetic >>
  ND_EQ,        // ==
  ND_NE,        // !=
  ND_LT,        // <
  ND_LE,        // <=
  ND_GT,        // >
  ND_GE,        // >=
  ND_ASSIGN,    // =
  ND_COND,      // ?:
  ND_COMMA,     // ,
  ND_MEMBER,    // . (struct member access)
  ND_ADDR,      // unary &
  ND_DEREF,     // unary *
  ND_NOT,       // !
  ND_BITNOT,    // ~
  ND_BSWAP,     // __builtin_bswap16・32・64（バイトの並びの入れ替え。型の大きさで）
  ND_RBIT,      // ビットの並びの入れ替え（__builtin_ctz は、これの ND_CLZ）
  ND_CLZ,       // __builtin_clz（入力の型の幅で。0 なら 32・64）
  ND_LOGAND,    // &&
  ND_LOGOR,     // ||
  ND_RETURN,    // "return"
  ND_IF,        // "if"
  ND_FOR,       // "for" or "while"
  ND_DO,        // "do"
  ND_SWITCH,    // "switch"
  ND_CASE,      // switch cases
  ND_DEFAULT,   // switch default case
  ND_BLOCK,     // { ... }
  ND_BREAK,
  ND_CONT,
  ND_GOTO,      // "goto"
  ND_GOTO_EXPR, // "goto" labels-as-values
  ND_ASM_GOTO,
  ND_LABEL,     // Labeled statement
  ND_LABEL_VAL, // [GNU] Labels-as-values
  ND_FUNCALL,   // Function call
  ND_EXPR_STMT, // Expression statement
  ND_STMT_EXPR, // Statement expression
  ND_VAR,       // Variable
  ND_NUM,       // Integer
  ND_CAST,      // Type cast
  ND_INIT_SEQ,
  ND_ASM,      // "asm"
  ND_CAS,      // Atomic compare-and-swap
  ND_EXCH,     // Atomic exchange
  ND_VA_START, // "va_start"
  ND_VA_COPY,  // "va_copy"
  ND_VA_ARG,   // "va_arg"
  ND_CHAIN,
  ND_ALLOCA,
  ND_ALLOCA_ZINIT,
  ND_ARITH_ASSIGN,
  ND_POST_INCDEC,
  ND_CKD_ARITH,
  ND_FRAME_ADDR,
  ND_RTN_ADDR,
  ND_THREAD_FENCE,
  ND_UNREACHABLE,
  ND_UNKNOWN,
} NodeKind;

typedef struct CaseRange CaseRange;
struct CaseRange {
  CaseRange *next;
  Node *label;
  int64_t lo;
  int64_t hi;
};

typedef union {
  uint64_t as64;
  uint32_t as32;
  uint8_t as8;
} BitBuf;

// AST node type
struct Node {
  Node *next;
  NodeKind kind;
  NodeKind arith_kind : 29; // Arithmetic Assignment
  bool is_exact : 1;        // ND_DIV: 割り切れる（ポインタの差 ÷ 要素の大きさ）
  bool no_label : 1;
  bool is_nonlval : 1;
  Type *ty;
  Token *tok; // Representative token
  CxVal *cx;  // 複素数の演算を書き換えた節の実部・虚部（cc/parse_complex.c）

  DeferStmt *dfr_from;
  DeferStmt *dfr_dest;

  ANON_UNION_START
  // Misc
  struct {
    Node *lhs;
    Node *rhs;
    Node *target;
    Obj *var;
    Member *member;
  } m;

  // Numeric literal
  struct {
    int64_t val;
    BitBuf *bitint_data;
    long_double_t fval;
    enum {
      MATH_CONSTANT_NOT = 0,
      MATH_CONSTANT_NANF,
      MATH_CONSTANT_INFF,
      MATH_CONSTANT_NANSF,
      MATH_CONSTANT_NANS,
      MATH_CONSTANT_NANSL,
    } constant;
  } num;

  // Block or statement expression
  struct {
    Node *body;
    Node *local_labels;
    Node *result;
  } blk;

  // if, ?:, for, do, while, switch
  struct {
    Node *cond;
    Node *then;
    ANON_UNION_START
    Node *els;
    Node *for_init;
    Node *sw_default;
    ANON_UNION_END
    ANON_UNION_START
    Node *for_inc;
    CaseRange *sw_cases;
    ANON_UNION_END
    int64_t id;
  } ctrl;

  // labels
  struct {
    Node *next;
    int64_t id;
  } lbl;

  // case
  struct {
    Node *parent_sw;
    int64_t id;
  } cases;

  // break, continue, goto
  struct {
    Node *parent_loop;
    Node *target;
  } jmp;

  // Function call
  struct {
    Node *expr;
    Obj *rtn_buf;
    Obj *args;
    Obj *alloca_args;
    int stk;        // 引数の置き場所（calling_convention）を決めてあれば、スタックで渡す量 + 1（ir_ssa.c の ir_scan_addr）
  } call;

  // Atomic compare-and-swap
  struct {
    Node *addr;
    Node *old_val;
    Node *new_val;
  } cas;

  // GNU inline assembly
  struct {
    Token *str_tok;
    AsmParam *outputs;
    AsmParam *inputs;
    Token *clobbers;
    AsmParam *labels;
    AsmContext *ctx; // backend defined
  } gasm;
  ANON_UNION_END
};

// Represents a block scope.
typedef struct Scope Scope;
struct Scope {
  Scope *parent;
  Scope *children;
  Scope *sibling_next;

  Obj *locals;
  LocalLabel *labels;
  Node *gotos;
  bool is_temporary;
  bool is_stmt;
  bool is_fn_base;
  bool has_label;
  bool has_alloca;

  HashMap vars;
  HashMap tags;
};

Node *new_cast(Node *expr, Type *ty);
int64_t const_expr(Token **rest, Token *tok);
int64_t eval_sign_extend(Type *ty, int64_t val);
void eval_fp(Node *node, FPVal *fval);
Obj *parse(Token *tok);
void parse_reset(void);
Token *skip_paren(Token *tok);
Node *new_node(NodeKind kind, Token *tok);
Node *new_var_node(Obj *obj, Token *tok);
Obj *new_lvar(Type *ty);
bool is_const_var(Obj *var);
bool is_const_expr(Node *node, int64_t *val);
uint64_t const_rbit(uint64_t v, int bits);     // ビットの並びの入れ替え（parse_builtin.c）
int const_clz(uint64_t v, int bits);
bool is_const_expr_strict(Node *node, int64_t *val);
bool is_const_fp(Node *node, FPVal *fval);
bool is_const_zero_bitint(Node *node);
bool equal_tok(Token *a, Token *b);
Obj *get_symbol_var(const char *);
Type *vla_cond_result_len(Type *ty1, Type *ty2, Type *base, Node **cond, Obj **cond_var);
