// -fopt-info（GCC と同じ名前・同じ形）: 速くした所（ループのベクトル化・インライン展開など）と、できなかった理由を
// 「FILE:LINE:COL: optimized: …」「… missed: …」で標準エラーに出す（2027-01-01）
//
// 出すコードには影響しない: 最適化の本体は「できたか」だけを知らせ、できなかった理由は、ここで式をたどり直して探す
// （指定しないときは何もしない）。関数の途中で中間表現をあきらめることがあるので、関数を出し終えるまでためておく。

#include "ir_vec_int.h"

TLS int opt_info;

// "-fopt-info" か "-fopt-info-vec-missed" などを OI_* に。読めなければ 0（GCC と同じ: 種類を書かなければ optimized、
// 対象を書かなければ全部）
int slimcc_parse_opt_info(const char *arg) {
  static const struct {
    const char *name;
    int bits;
  } tab[] = {{"optimized", OI_OPTIMIZED}, {"missed", OI_MISSED}, {"note", 0}, {"all", OI_OPTIMIZED | OI_MISSED},
             {"vec", OI_VEC}, {"loop", OI_LOOP}, {"inline", OI_INLINE}, {"optall", OI_VEC | OI_LOOP | OI_INLINE}};
  const char *p = arg;
  if (strncmp(p, "-fopt-info", 10))
    return 0;
  int v = 0;
  for (p += 10; *p;) {
    if (*p++ != '-')
      return 0;
    size_t n = strcspn(p, "-"), i = 0;
    while (i < sizeof tab / sizeof *tab && (strlen(tab[i].name) != n || memcmp(tab[i].name, p, n)))
      i++;
    if (i == sizeof tab / sizeof *tab)
      return 0;
    v |= tab[i].bits;
    p += n;
  }
  if (!(v & (OI_OPTIMIZED | OI_MISSED)))
    v |= OI_OPTIMIZED;
  if (!(v & (OI_VEC | OI_LOOP | OI_INLINE)))
    v |= OI_VEC | OI_LOOP | OI_INLINE;
  return v;
}

typedef struct {
  const char *loc;    // 同じ所を 2 度出さない（ループの展開などで、同じ式を何度も通る）
  int what;
  char *text;         // NULL なら、出さない印だけ
} Report;
static TLS Report *reports;
static TLS int nreports, capreports;

void ir_report_reset(void) {
  reports = NULL;
  nreports = capreports = 0;
}

static void add(Token *tok, int what, char *text) {
  const char *loc = tok ? tok->loc : NULL;
  for (int i = 0; i < nreports; i++)
    if (reports[i].loc == loc && (reports[i].what & what & (OI_VEC | OI_LOOP | OI_INLINE)))
      return;
  reports = ir_grow(reports, &capreports, nreports + 1, sizeof *reports);
  reports[nreports++] = (Report){loc, what, text};
}

// この所は、もう知らせなくてよい（外側のループと一緒にベクトル化した内側のループ）
void ir_report_skip(Token *tok, int what) {
  if (opt_info)
    add(tok, what, NULL);
}

// 付いてくるヘッダー・ライブラリのファイルか（/usr の下でも、見本やコマンドは知らせる）
static bool is_system_file(const char *name) {
  return !strncmp(name, "/usr/include/", 13) || !strncmp(name, "/usr/lib/", 9) || !strncmp(name, "/usr/local/include/", 19);
}

// what は OI_OPTIMIZED か OI_MISSED と、対象 1 つ
void ir_report(Token *tok, int what, const char *fmt, ...) {
  if (!(opt_info & what & (OI_OPTIMIZED | OI_MISSED)) || !(opt_info & what & (OI_VEC | OI_LOOP | OI_INLINE)) || !tok)
    return;
  Token *at = tok;
  while (at->origin)      // マクロの中なら、使った所
    at = at->origin;
  if (at->file->is_placeholder || is_system_file(at->file->name))
    return;
  const char *line = at->loc;
  while (line > at->file->contents && line[-1] != '\n')
    line--;
  char buf[512];
  int n = snprintf(buf, sizeof buf, "%s:%d:%d: %s: ", at->file->name, at->line_no,
                   display_width((char *)line, at->loc - line) + 1, what & OI_MISSED ? "missed" : "optimized");
  if (n < 0 || n >= (int)sizeof buf)
    return;
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(buf + n, sizeof buf - n, fmt, ap);
  va_end(ap);
  char *text = ir_alloc(strlen(buf) + 1);
  strcpy(text, buf);
  add(at, what, text);
}

// 関数を出し終えた: ためたものを出す
void ir_report_flush(void) {
  for (int i = 0; i < nreports; i++)
    if (reports[i].text)
      fprintf(stderr, "%s\n", reports[i].text);
  ir_report_reset();
}

// 関数を最適化せずに出す（ためたものは捨てる）
void ir_report_plain(Obj *fn, const char *why) {
  ir_report_reset();
  if (!opt_info || !fn->body)
    return;
  ir_report(fn->body->tok, OI_MISSED | OI_LOOP, "function '%s' is not optimized: %s", fn->name, why);
  ir_report_flush();
}

//
// ベクトル化できなかった理由
//
typedef struct {
  VecPlan *P;
  Token *at;
  char *msg;
  int depth;
} Why;

static bool why(Why *w, Node *n, const char *fmt, ...) {
  char buf[256];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(buf, sizeof buf, fmt, ap);
  va_end(ap);
  w->msg = ir_alloc(strlen(buf) + 1);
  strcpy(w->msg, buf);
  w->at = n->tok;
  return true;
}

// 変数の名前（局所変数の Obj は名前を持たないので、ソースの字句から。%.*s に渡す）
#define NAME(n) (int)(n)->tok->len, (n)->tok->loc

// 式 n に変数 v の読み出しがあるか
static bool reads(Node *n, Obj *v, int depth) {
  if (!n || depth > 32)
    return false;
  switch (n->kind) {
  case ND_VAR:
    return n->m.var == v;
  case ND_COND:
    return reads(n->ctrl.cond, v, depth + 1) || reads(n->ctrl.then, v, depth + 1) || reads(n->ctrl.els, v, depth + 1);
  case ND_NUM: case ND_FUNCALL: case ND_NULL_EXPR:
    return false;
  case ND_CAST: case ND_POS: case ND_NEG: case ND_NOT: case ND_BITNOT: case ND_DEREF: case ND_MEMBER: case ND_ADDR:
    return reads(n->m.lhs, v, depth + 1);
  case ND_ADD: case ND_SUB: case ND_MUL: case ND_DIV: case ND_REM: case ND_BITAND: case ND_BITOR: case ND_BITXOR:
  case ND_SHL: case ND_SHR: case ND_SAR: case ND_EQ: case ND_NE: case ND_LT: case ND_LE: case ND_GT: case ND_GE:
  case ND_LOGAND: case ND_LOGOR: case ND_COMMA: case ND_CHAIN:
    return reads(n->m.lhs, v, depth + 1) || reads(n->m.rhs, v, depth + 1);
  default:
    return false;
  }
}

// ループの形（途中で抜ける・呼び出しなど）。見つければ true
static bool why_form(Why *w, Node *n) {
  if (!n || w->depth > 64)
    return false;
  w->depth++;
  bool r = false;
  switch (n->kind) {
  case ND_FUNCALL:
    if (is_direct_fncall(n->call.expr))
      r = why(w, n, "it calls a function ('%s')", n->call.expr->m.var->name);
    else
      r = why(w, n, "it calls a function through a pointer");
    break;
  case ND_BREAK: case ND_RETURN: case ND_GOTO: case ND_GOTO_EXPR:
    r = why(w, n, "it can leave the loop early (%s)", n->kind == ND_BREAK ? "break" : n->kind == ND_RETURN ? "return" : "goto");
    break;
  case ND_CONT: r = why(w, n, "it uses continue (write the rest as an if)"); break;
  case ND_SWITCH: r = why(w, n, "it contains a switch"); break;
  case ND_ASM: case ND_ASM_GOTO: r = why(w, n, "it contains inline assembly"); break;
  case ND_CAS: case ND_EXCH: r = why(w, n, "it contains an atomic operation"); break;
  case ND_LABEL: r = why(w, n, "it contains a label"); break;
  case ND_BLOCK:
    for (Node *c = n->blk.body; c && !r; c = c->next)
      r = why_form(w, c);
    break;
  case ND_IF: case ND_COND:
    r = why_form(w, n->ctrl.cond) || why_form(w, n->ctrl.then) || why_form(w, n->ctrl.els);
    break;
  case ND_EXPR_STMT: case ND_CAST: case ND_POS: case ND_NEG: case ND_NOT: case ND_BITNOT: case ND_DEREF: case ND_MEMBER:
  case ND_ADDR:
    r = why_form(w, n->m.lhs);
    break;
  case ND_ADD: case ND_SUB: case ND_MUL: case ND_DIV: case ND_REM: case ND_BITAND: case ND_BITOR: case ND_BITXOR:
  case ND_SHL: case ND_SHR: case ND_SAR: case ND_EQ: case ND_NE: case ND_LT: case ND_LE: case ND_GT: case ND_GE:
  case ND_LOGAND: case ND_LOGOR: case ND_COMMA: case ND_CHAIN: case ND_ASSIGN: case ND_ARITH_ASSIGN:
    r = why_form(w, n->m.lhs) || why_form(w, n->m.rhs);
    break;
  default:
    break;
  }
  w->depth--;
  return r;
}

// 読み書きする場所
static bool why_place(Why *w, Node *lv) {
  VecPlan *P = w->P;
  Type *ty = lv->ty;
  if (ir_is_bitfield(lv))
    return why(w, lv, "it uses a bit-field");
  if (ty->qual & (Q_VOLATILE | Q_ATOMIC))
    return why(w, lv, "it uses a volatile or atomic object");
  VecClass cls = ir_vec_class(ty);
  if (!cls)
    return is_integer(ty) && ty->size == 8 ? why(w, lv, "it works on 64-bit integers")
                                           : why(w, lv, "it works on a type that is not vectorized");
  VecLin l;
  if (!ir_vec_lin_addr(P, lv, &l))
    return why(w, lv, "the address does not move by a fixed step (as in a[b[i]])");
  l.c *= P->step;
  if (l.c == 0)
    return why(w, lv, "it writes the same place every time");
  if (l.c < 0)
    return why(w, lv, "it goes through memory backwards");
  if (l.c > 4 * ty->size || l.c % ty->size)
    return why(w, lv, "it goes through memory in steps of %lld bytes, and uses only %d of them", (long long)l.c, (int)ty->size);
  return false;
}

static bool why_expr(Why *w, Node *n) {
  if (!n || w->depth > 64)
    return false;
  VecPlan *P = w->P;
  if (n->ty && n->kind != ND_ASSIGN && n->kind != ND_ARITH_ASSIGN && ir_vec_invariant(P, n, 0))
    return false;
  w->depth++;
  bool r = false;
  switch (n->kind) {
  case ND_DEREF: case ND_MEMBER:
    r = why_place(w, n);
    break;
  case ND_VAR:
    if (!ir_is_ssa_node(n))
      r = why(w, n, "'%.*s' lives in memory (its address is taken, or it is global, static or volatile)",
              NAME(n));
    break;
  case ND_REM:
    r = why(w, n, "it uses %% (there is no vector instruction for it)");
    break;
  case ND_DIV:
    if (is_integer(n->ty))
      r = why_expr(w, n->m.lhs) || why(w, n, "it divides integers (only unsigned values by a power of 2 are vectorized)");
    else
      r = why_expr(w, n->m.lhs) || why_expr(w, n->m.rhs) ||
          why(w, n, "it divides (only division by a constant power of 2 is vectorized)");
    break;
  case ND_COND:
    r = why_expr(w, n->ctrl.cond) || why_expr(w, n->ctrl.then) || why_expr(w, n->ctrl.els);
    break;
  case ND_CAST: case ND_POS: case ND_NEG: case ND_NOT: case ND_BITNOT:
    r = why_expr(w, n->m.lhs);
    if (!r && n->kind == ND_CAST && n->ty && is_integer(n->ty) && n->ty->size == 8 && n->m.lhs->kind != ND_VAR)
      r = why(w, n, "it computes with 64-bit integers");
    break;
  case ND_ADD: case ND_SUB: case ND_MUL: case ND_BITAND: case ND_BITOR: case ND_BITXOR: case ND_SHL: case ND_SHR:
  case ND_SAR: case ND_EQ: case ND_NE: case ND_LT: case ND_LE: case ND_GT: case ND_GE: case ND_LOGAND: case ND_LOGOR:
    r = why_expr(w, n->m.lhs) || why_expr(w, n->m.rhs);
    break;
  default:
    break;
  }
  w->depth--;
  return r;
}

// 代入 lv = rhs（arith なら lv op= rhs）
static bool why_assign(Why *w, Node *n, Node *lv, Node *rhs, bool arith, bool cond) {
  if (lv->kind == ND_VAR) {
    Obj *v = lv->m.var;
    if (v == w->P->var)
      return why(w, n, "it changes the loop variable '%.*s' inside the loop", NAME(lv));
    if (!ir_is_ssa_node(lv))
      return why(w, n, "'%.*s' lives in memory (its address is taken, or it is global, static or volatile)",
                 NAME(lv));
    bool carried = arith || reads(rhs, v, 0);
    if (carried && is_flonum(v->ty))
      return why(w, n, "adding up '%.*s' in another order would change the floating-point result", NAME(lv));
    if (why_expr(w, rhs))
      return true;
    if (carried && v->ty->size == 8)
      return why(w, n, "'%.*s' is a 64-bit total (only 32-bit ones are vectorized)", NAME(lv));
    return false;
  }
  if (cond)
    return why(w, n, "it writes memory only when a condition holds");
  return why_place(w, lv) || why_expr(w, rhs);
}

static bool why_stmt(Why *w, Node *n, bool cond) {
  if (!n || w->depth > 64)
    return false;
  w->depth++;
  bool r = false;
  switch (n->kind) {
  case ND_BLOCK:
    for (Node *c = n->blk.body; c && !r; c = c->next)
      r = why_stmt(w, c, cond);
    break;
  case ND_EXPR_STMT: {
    Node *e = ir_vec_strip_void(n->m.lhs);
    r = e && why_stmt(w, e, cond);
    break;
  }
  case ND_COMMA: case ND_CHAIN:
    r = why_stmt(w, n->m.lhs, cond) || why_stmt(w, n->m.rhs, cond);
    break;
  case ND_ASSIGN:
    r = why_assign(w, n, n->m.lhs, n->m.rhs, false, cond);
    break;
  case ND_ARITH_ASSIGN:
    r = why_assign(w, n, n->m.lhs, n->m.rhs, true, cond);
    break;
  case ND_IF:
    r = why_expr(w, n->ctrl.cond) || why_stmt(w, n->ctrl.then, true) || why_stmt(w, n->ctrl.els, true);
    break;
  default:
    break;
  }
  w->depth--;
  return r;
}

// いちばん内側のループか（外側のループは、知らせても読む人の役に立たない）
static bool innermost(Node *n, int depth) {
  if (!n || depth > 64)
    return true;
  switch (n->kind) {
  case ND_FOR: case ND_DO:
    return false;
  case ND_BLOCK:
    for (Node *c = n->blk.body; c; c = c->next)
      if (!innermost(c, depth + 1))
        return false;
    return true;
  case ND_IF: case ND_SWITCH:
    return innermost(n->ctrl.then, depth + 1) && innermost(n->ctrl.els, depth + 1);
  case ND_LABEL: case ND_CASE: case ND_DEFAULT:
    return true;
  default:
    return true;
  }
}

// ループ node をベクトル化できなかった。P は調べかけの計画（形だけで断ったときは NULL）
void ir_report_novec(Node *node, VecPlan *P, VecFail fail) {
  if (!(opt_info & OI_MISSED) || !(opt_info & OI_VEC) || ir_ninlines || !innermost(node->ctrl.then, 0))
    return;
  Why w = {.P = P, .at = node->tok};
  Obj *var;
  int64_t step;
  if (!why_form(&w, node->ctrl.cond) && !why_form(&w, node->ctrl.then)) {
    if (fail == VF_FORM) {
      if (!node->ctrl.cond)
        why(&w, node, "it has no condition");
      else if (!node->ctrl.for_inc || !ir_loop_step(node->ctrl.for_inc, &var, &step))
        why(&w, node, "it is not a counted loop (for (i = a; i < n; i++))");
      else if (step < 1)
        why(&w, node, "it counts down");
      else if (step > 16)
        why(&w, node, "the step is too large");
      else
        why(&w, node, "the loop variable is not an int or a long");
    } else if (fail == VF_COND) {
      Node *c = node->ctrl.cond;
      if (c->kind != ND_LT && c->kind != ND_LE && c->kind != ND_GT && c->kind != ND_GE)
        why(&w, c, "the condition is not <, <=, > or >=");
      else
        why(&w, c, "the number of iterations is not known before the loop (the limit may change inside it, or the "
                   "unsigned loop variable may wrap around)");
    } else if (fail == VF_OVERLAP) {
      why(&w, node, "an iteration uses a value that a nearby earlier one wrote");
    } else if (fail == VF_FEW) {
      why(&w, node, "it runs too few times");
    } else if (!why_stmt(&w, node->ctrl.then, false)) {
      why(&w, node, "slimcc does not know how to vectorize this body");
    }
  }
  // 位置はループの頭（GCC と同じ）。理由の場所は、行が違えば添える
  Token *at = w.at;
  while (at && at->origin)
    at = at->origin;
  char where[32] = "";
  if (at && at->line_no != node->tok->line_no)
    snprintf(where, sizeof where, " (line %d)", (int)at->line_no);
  ir_report(node->tok, OI_MISSED | OI_VEC, "couldn't vectorize loop: %s%s", w.msg, where);
}

// 呼び出し node を展開しなかった。このファイルに本体のある関数だけ
void ir_report_noinline(Node *node, int limit) {
  if (!(opt_info & OI_MISSED) || !(opt_info & OI_INLINE) || ir_ninlines || !is_direct_fncall(node->call.expr))
    return;
  Obj *fn = node->call.expr->m.var;
  if (!fn->body && !fn->is_static)
    return;     // ほかのファイル・ライブラリの関数
  const char *name = fn->name;
  int what = OI_MISSED | OI_INLINE;
  if (fn == ir_fn)
    ir_report(node->tok, what, "'%s' not inlined: it calls itself", name);
  else if (fn->is_noinline)
    ir_report(node->tok, what, "'%s' not inlined: it is marked noinline", name);
  else if (!fn->ir_done)
    ir_report(node->tok, what, "'%s' not inlined: it is defined later in the file (move it above '%s')", name, ir_fn->name);
  else if (!fn->ir_inlinable)
    ir_report(node->tok, what, "'%s' not inlined: it uses something that cannot be copied into the caller", name);
  else if (fn->ir_size > limit)
    ir_report(node->tok, what, "'%s' not inlined: too large (%d > %d instructions)", name, fn->ir_size, limit);
  else
    ir_report(node->tok, what, "'%s' not inlined", name);
}
