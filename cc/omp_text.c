// OpenMP: 文と字句の並びを組み立てる、文の終わりを探す

#include "omp_int.h"

// OpenMP（-fopenmp。parse.c の終わりで取り込む）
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
TLS int omp_counter;  // 生成する名前の番号
TLS File *omp_file;   // 生成した字句のファイル（pragma の字句のもの）
TLS char *omp_lb_done;  // target: GPU が済ませた繰り返しの数の変数（omp_for_loop が下端に足す）

void omp_addn(OmpStr *s, const char *t, size_t n) {
  if (s->len + n + 1 > s->cap) {
    size_t cap = s->cap ? s->cap * 2 : 256;
    while (cap < s->len + n + 1)
      cap *= 2;
    s->p = realloc(s->p, cap);
    s->cap = cap;
  }
  memcpy(s->p + s->len, t, n);
  s->len += n;
  s->p[s->len] = '\0';
}

void omp_addf(OmpStr *s, const char *fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  int n = vsnprintf(NULL, 0, fmt, ap);
  va_end(ap);
  char *buf = malloc(n + 1);
  va_start(ap, fmt);
  vsnprintf(buf, n + 1, fmt, ap);
  va_end(ap);
  omp_addn(s, buf, n);
  free(buf);
}

// 字句 [s, e) の文字を、空白でつないで足す
static void omp_add_toks(OmpStr *s, Token *b, Token *e) {
  for (Token *t = b; t && t != e && t->kind != TK_EOF; t = t->next) {
    omp_add(s, " ");
    omp_addn(s, t->loc, t->len);
  }
}

char *omp_tok_text(Token *b, Token *e) {
  OmpStr s = {0};
  omp_add_toks(&s, b, e);
  if (!s.p)
    omp_add(&s, "");
  return s.p;
}

// 文字列を、パーサーが読める字句の並びにする（キーワードの区別も）。終わりは TK_EOF
Token *omp_tokenize(const char *src) {
  size_t n = strlen(src);
  char *buf = calloc(1, n + 2);
  memcpy(buf, src, n);
  buf[n] = '\n';
  // ファイルは pragma の字句のものを写して使う（new_file は前処理の領域に名前を足すが、その領域はもう捨ててある）
  File *f = calloc(1, sizeof(File));
  *f = *omp_file;
  f->contents = buf;
  Token *t = tokenize(f, NULL, NULL);
  // attr_next は字句を作るときの alloc_next と同じ場所なので、空にする（残すと、属性の並びに見えてしまう）
  for (Token *k = t;; k = k->next) {
    k->attr_next = NULL;
    if (k->kind == TK_EOF)
      break;
    if (k->kind == TK_IDENT)
      k->kind = ident_keyword(k);
  }
  return t;
}

// ---- 文の終わりを探す（字句で）----
static Token *omp_skip_braces(Token *tok) {
  int depth = 0;
  for (; tok->kind != TK_EOF; tok = tok->next) {
    if (tok->kind == TK_LCURLY)
      depth++;
    else if (tok->kind == TK_RCURLY && --depth == 0)
      return tok->next;
  }
  error_tok(tok, "OpenMP: unterminated block");
}

Token *omp_skip_stmt(Token *tok) {
  switch (tok->kind) {
  case TK_LCURLY:
    return omp_skip_braces(tok);
  case TK_PRAGMA:
    return omp_skip_stmt(omp_skip_line(tok));
  case TK_if: {
    tok = omp_skip_stmt(skip_paren(skip_tk(tok->next, TK_LPAREN)));
    if (tok->kind == TK_else)
      tok = omp_skip_stmt(tok->next);
    return tok;
  }
  case TK_for:
  case TK_while:
  case TK_switch:
    return omp_skip_stmt(skip_paren(skip_tk(tok->next, TK_LPAREN)));
  case TK_do:
    tok = omp_skip_stmt(tok->next);
    tok = skip_paren(skip_tk(skip_tk(tok, TK_while), TK_LPAREN));
    return skip_tk(tok, TK_SEMI);
  default:
    break;
  }
  if (tok->kind == TK_IDENT && tok->next->kind == TK_COLON)
    return omp_skip_stmt(tok->next->next);
  int depth = 0;
  for (; tok->kind != TK_EOF; tok = tok->next) {
    if (tok->kind == TK_LPAREN || tok->kind == TK_LBRACK || tok->kind == TK_LCURLY)
      depth++;
    else if (tok->kind == TK_RPAREN || tok->kind == TK_RBRACK || tok->kind == TK_RCURLY)
      depth--;
    else if (tok->kind == TK_SEMI && depth == 0)
      return tok->next;
  }
  error_tok(tok, "OpenMP: expected a statement");
}
