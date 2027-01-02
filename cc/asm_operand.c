// 内蔵アセンブラ: 字句・式の読み方、オペランドの切り分け

#include "asm_int.h"

static Expr parse_expr(const char **rest, const char *p);

//
// 字句の処理
//

// シンボル名（"..." で囲んだものも）を読む。読めなければ NULL
char *read_symbol(const char **rest, const char *p) {
  p = skip_space(p);
  if (*p == '"') {
    const char *q = p + 1;
    while (*q && *q != '"')
      q++;
    if (*q != '"')
      asm_error("unterminated symbol name");
    *rest = q + 1;
    return tmp_strndup(p + 1, q - p - 1);
  }
  if (!is_sym_char(*p) || Isdigit(*p))
    return NULL;
  const char *q = p;
  while (is_sym_char(*q))
    q++;
  *rest = q;
  return tmp_strndup(p, q - p);
}

TLS bool expr_allow_sub;   // dir_data の間だけ、まだ定義していないラベルの差を受け付ける

static Expr parse_primary(const char **rest, const char *p) {
  p = skip_space(p);
  if (*p == '#')
    p = skip_space(p + 1);
  if (*p == '(') {
    Expr e = parse_expr(&p, p + 1);
    p = skip_space(p);
    if (*p != ')')
      asm_error("expected ')'");
    *rest = p + 1;
    return e;
  }
  if (*p == '-') {
    Expr e = parse_primary(rest, p + 1);
    if (e.sym)
      asm_error("cannot negate a symbol");
    e.val = (int64_t)(0 - (uint64_t)e.val);   // INT64_MIN でも未定義動作にしない
    return e;
  }
  if (*p == '+')
    return parse_primary(rest, p + 1);
  if (*p == '~') {
    Expr e = parse_primary(rest, p + 1);
    if (e.sym)
      asm_error("cannot invert a symbol");
    e.val = ~e.val;
    return e;
  }
  if (*p == '\'') {
    if (p[1] && p[2] == '\'') {
      *rest = p + 3;
      return (Expr){.val = (unsigned char)p[1]};
    }
    asm_error("bad character constant");
  }
  if (Isdigit(*p)) {
    // 数字のローカルラベルの参照（1b、1f）
    if (p[1] == 'b' || p[1] == 'f') {
      if (!is_sym_char(p[2])) {
        int n = *p - '0';
        int idx = p[1] == 'b' ? numlabel_count[n] - 1 : numlabel_count[n];
        if (idx < 0)
          asm_error("undefined local label %cb", *p);
        *rest = p + 2;
        return (Expr){.sym = numlabel_name(n, idx)};
      }
    }
    char *end;
    uint64_t v = strtoull(p, &end, 0);
    // C の整数の接尾辞（GNU as と同じく読み飛ばす）
    while (*end == 'u' || *end == 'U' || *end == 'l' || *end == 'L')
      end++;
    *rest = end;
    return (Expr){.val = (int64_t)v};
  }
  if (*p == '.' && !is_sym_char(p[1])) {
    *rest = p + 1;
    return (Expr){.sym = tmp_format(".L.asm.dot.%d.%" PRIi64, asm_cur_sect->index, asm_cur_sect->size)};
  }
  char *name = read_symbol(rest, p);
  if (!name)
    asm_error("expected an expression: '%s'", p);
  return (Expr){.sym = name};
}

// "." を参照したとき用に、現在位置にシンボルを置く
static void bind_dot(Expr *e) {
  if (e->sym && has_prefix(e->sym, ".L.asm.dot.")) {
    AsmSymbol *s = asm_get_symbol(e->sym);
    if (!s->defined) {
      s->defined = true;
      s->sect = asm_cur_sect;
      s->value = asm_cur_sect->size;
    }
  }
}

static Expr parse_term(const char **rest, const char *p) {
  Expr e = parse_primary(&p, p);
  bind_dot(&e);
  for (;;) {
    p = skip_space(p);
    if (*p == '*' || *p == '/' || *p == '%' || (p[0] == '<' && p[1] == '<') ||
        (p[0] == '>' && p[1] == '>') || *p == '&' || *p == '|' || *p == '^') {
      char op = *p;
      p += (op == '<' || op == '>') ? 2 : 1;
      Expr r = parse_primary(&p, p);
      int64_t a = expr_const(e), b = expr_const(r);
      switch (op) {
      case '*': e.val = a * b; break;
      case '/': if (!b) asm_error("division by zero"); e.val = a / b; break;
      case '%': if (!b) asm_error("division by zero"); e.val = a % b; break;
      case '<': e.val = (uint64_t)a << b; break;
      case '>': e.val = a >> b; break;
      case '&': e.val = a & b; break;
      case '|': e.val = a | b; break;
      case '^': e.val = a ^ b; break;
      }
      continue;
    }
    break;
  }
  *rest = p;
  return e;
}

static Expr parse_expr(const char **rest, const char *p) {
  Expr e = parse_term(&p, p);
  for (;;) {
    p = skip_space(p);
    if (*p != '+' && *p != '-')
      break;
    char op = *p;
    Expr r = parse_term(&p, p + 1);
    if (op == '+') {
      if (e.sym && r.sym)
        asm_error("cannot add two symbols");
      if (r.sym)
        e.sym = r.sym;
      e.val += r.val;
      continue;
    }
    // シンボル - シンボル（同じセクションで定義済みなら定数）
    if (r.sym) {
      if (!e.sym)
        asm_error("cannot subtract a symbol from a constant");
      AsmSymbol *a = resolve_symbol(asm_get_symbol(e.sym));
      AsmSymbol *b = resolve_symbol(asm_get_symbol(r.sym));
      if ((!a->defined || !b->defined) && expr_allow_sub && !e.sub && !r.sub) {
        e.sub = r.sym;            // 最後に確かめる（FX_DIFF32）
        e.val -= r.val;
        continue;
      }
      if (!a->defined || !b->defined || a->sect != b->sect)
        asm_error("cannot subtract symbols in different sections");
      e.val = a->value + e.val - b->value - r.val;
      e.sym = NULL;
      continue;
    }
    e.val -= r.val;
  }
  *rest = p;
  return e;
}

Expr parse_expr_all(const char *p) {
  Expr e = parse_expr(&p, p);
  if (*skip_space(p))
    asm_error("junk at end of expression: '%s'", p);
  return e;
}

//
// オペランド
//

// 文を、カッコの外のカンマで区切る
int split_operands(char *s, char **ops) {
  int n = 0;
  int depth = 0;
  bool in_str = false;
  char *start = s;
  for (char *p = s;; p++) {
    if (*p == '"')
      in_str = !in_str;
    if (!in_str) {
      if (*p == '[' || *p == '{' || *p == '(')
        depth++;
      else if (*p == ']' || *p == '}' || *p == ')')
        depth--;
    }
    if (*p == '\0' || (*p == ',' && depth == 0 && !in_str)) {
      bool end = *p == '\0';
      char *b = (char *)skip_space(start);
      char *e = p;
      while (e > b && (e[-1] == ' ' || e[-1] == '\t'))
        e--;
      if (e > b || !end) {
        if (n == MAX_OPS)
          asm_error("too many operands");
        // s の中で区切る（呼び出し元は s を写したものを渡し、後で使わない。前は 1 つずつ写していた。2026-11-15）
        *e = '\0';
        ops[n++] = b;
      }
      if (end)
        break;
      start = p + 1;
    }
  }
  return n;
}
