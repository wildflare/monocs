// OpenMP（omp*.c）の中だけの宣言
//
//   omp.c          指示の振り分け、parallel、ループでない指示
//   omp_text.c     文と字句の並びを組み立てる
//   omp_clause.c   節（private・reduction など）
//   omp_loop.c     for を書き換える
//   omp_outline.c  文を関数に切り出す
//   omp_target.c   target のループ（GPU の機械語は qpu_*.c）
//
// OpenMP（-fopenmp）
//
// #pragma omp parallel の文は、新しい関数（__omp_fn_N(void **ctx)）として、今の関数の中にいるまま読む
// （omp_outline）。中から外の関数の局所変数を名前で見つけたら、ctx で渡されたポインタを通して使う形にする
// （omp_ref。OpenMP の既定どおり共有）。外の関数の側には「変数のアドレスを ctx に並べて
// __monocs_omp_parallel(関数, ctx, スレッドの数, if) を呼ぶ」コードを置く。ランタイムは os/libc/omp.c。
// #pragma omp for は、繰り返しの頭（for (int i = a; i < b; i += s) の形）を読み、自分の受け持ちの範囲だけを
// 回す形の字句に書き換えて読む。中の文は元の字句のまま。
// ほかに critical・atomic・barrier・single・master・masked・flush・task（その場で動かす）・taskwait、
// 節は num_threads・if・private・firstprivate・shared・default・reduction・schedule（static・dynamic・
// guided・auto・runtime）・nowait・collapse（外側の繰り返しだけを分ける）。simd・declare・ordered は読み捨てる。
#pragma once

#include "parse_int.h"

typedef struct {
  char *p;
  size_t len, cap;
} OmpStr;

// ---- 字句の並びを組み立てる（生成した文字と、元の字句をつなぐ）----
typedef struct {
  Token head;
  Token *tail;
} OmpBuild;

// ---- 指示と節 ----
#define OMP_MAX_VARS 32

typedef struct {
  int n;
  Token *names[OMP_MAX_VARS];
  char op[OMP_MAX_VARS][8];     // reduction の演算子（+ * - & | ^ && || max min）
} OmpVars;

typedef struct {
  char *num_threads, *if_expr;  // 式の文字（NULL ならなし）
  OmpVars priv, firstpriv, red;
  int schedule;                 // 0 static、1 dynamic
  char *chunk;
  bool nowait;
  int collapse;                 // collapse(n) の n（CPU では外側だけを分ける。target の GPU は 2 まで）
  // map の項目（target の GPU が、ばらばらの番地から読むポインタの範囲を知るため）。P[lo:len] の lo・len の式の文字
  int nmap;
  Token *map_name[OMP_MAX_VARS];
  char *map_lo[OMP_MAX_VARS], *map_len[OMP_MAX_VARS];
} OmpClauses;

// ---- #pragma omp parallel: 文を関数に切り出す ----
typedef struct OmpOutline OmpOutline;

struct OmpOutline {
  OmpOutline *outer;
  Scope *base;          // 切り出した関数の、いちばん外のスコープ
  Obj *ctx;             // 引数 void **ctx
  int n, cap;
  Obj **vars;           // 外の関数の変数
  Obj **ptrs;           // それを指すポインタ（切り出した関数の局所変数）
  Token **names;
};

// omp_text.c
extern TLS int omp_counter;  // 生成する名前の番号
extern TLS File *omp_file;  // 生成した字句のファイル（pragma の字句のもの）
extern TLS char *omp_lb_done;  // target: GPU が済ませた繰り返しの数の変数（omp_for_loop が下端に足す）
void omp_addn(OmpStr *s, const char *t, size_t n);
void omp_addf(OmpStr *s, const char *fmt, ...);
char *omp_tok_text(Token *b, Token *e);
Token *omp_tokenize(const char *src);
Token *omp_skip_stmt(Token *tok);

// omp_clause.c
extern const char omp_decls[];
void omp_clauses(Token *tok, OmpClauses *c);
void omp_data_clauses(OmpClauses *c, int id, OmpStr *pre, OmpStr *in, OmpStr *post);

// omp_loop.c
void omp_for_loop(OmpBuild *b, Token **rest, Token *tok, OmpClauses *c, bool in_parallel_for);

// omp_outline.c
extern TLS OmpOutline *omp_outline;
Node *omp_ref(Obj *var, Token *tok, bool past_base);
Node *omp_outline_region(Token *body, Token *at, char *num_threads, char *if_expr, Token *cont, Token **rest);

// omp_target.c
Node *omp_target_loop(Token **rest, Token *d, Token *k, Token *stmt_tok);

// omp.c
Node *omp_parallel(Token **rest, Token *d, Token *k, bool is_for, Token *stmt_tok);
Node *omp_directive(Token **rest, Token *tok);

static inline void omp_add(OmpStr *s, const char *t) {
  omp_addn(s, t, strlen(t));
}

static inline void ob_init(OmpBuild *b) {
  b->head = (Token){0};
  b->tail = &b->head;
}

static inline void ob_text(OmpBuild *b, const char *src) {
  Token *t = omp_tokenize(src);
  for (; t->kind != TK_EOF; t = t->next)
    b->tail = b->tail->next = t;
}

// 元の字句 [s, e) をそのまま足す（つなぎ替えるので、同じ字句は 1 回だけ）
static inline void ob_range(OmpBuild *b, Token *s, Token *e) {
  for (Token *t = s; t != e; t = t->next)
    b->tail = b->tail->next = t;
}

static inline Token *ob_finish(OmpBuild *b, Token *cont) {
  b->tail->next = cont;
  return b->head.next;
}

static inline Token *omp_skip_line(Token *tok) {
  tok = tok->next;
  while (tok->kind != TK_EOF && !tok->at_bol)
    tok = tok->next;
  return tok;
}

static inline char *omp_name(Token *t) {
  return arena_format(&ast_arena, "%.*s", t->len, t->loc);
}

// 前のコンパイルが途中で（エラーで）抜けたときの状態を消す（libslimcc。parse_reset から）
static inline void omp_reset(void) {
  omp_outline = NULL;
  omp_counter = 0;
  omp_file = NULL;
  omp_lb_done = NULL;
}
