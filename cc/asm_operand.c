// 内蔵アセンブラ: 字句・式・オペランドの読み方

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

bool parse_reg(const char *s, Reg *r) {
  *r = (Reg){0};
  s = skip_space(s);
  // x12・w9・d16 などは、特別な名前（sp・xzr など）より先に、数字を自分で読む（strcmp・strtol を
  // 呼ばない。実機で内蔵アセンブラの時間の多くがここだった。2026-11-15）
  if (Isdigit(s[1])) {
    char c = Tolower(s[0]);
    if (!strchr("xwbhsdqv", c))
      return false;
    const char *e = s + 1;
    long n = 0;
    while (Isdigit(*e) && n <= 31)
      n = n * 10 + (*e++ - '0');
    if (c != 'v' && *e == '\0' && n <= 31) {
      r->num = n;
      switch (c) {
      case 'x': r->kind = RK_X; break;
      case 'w': r->kind = RK_W; break;
      case 'b': r->kind = RK_B; break;
      case 'h': r->kind = RK_H; break;
      case 's': r->kind = RK_S; break;
      case 'd': r->kind = RK_D; break;
      case 'q': r->kind = RK_Q; break;
      }
      return !((c == 'x' || c == 'w') && n > 30);
    }
    // v のレジスタ・後ろに続きがあるものは下の今までの読み方で
  }
  if (!strcmp(s, "sp")) {
    r->kind = RK_SP, r->num = 31;
    return true;
  }
  if (!strcmp(s, "wsp")) {
    r->kind = RK_WSP, r->num = 31;
    return true;
  }
  if (!strcmp(s, "xzr")) {
    r->kind = RK_X, r->num = 31;
    return true;
  }
  if (!strcmp(s, "wzr")) {
    r->kind = RK_W, r->num = 31;
    return true;
  }
  if (!strcmp(s, "fp")) {
    r->kind = RK_X, r->num = 29;
    return true;
  }
  if (!strcmp(s, "lr")) {
    r->kind = RK_X, r->num = 30;
    return true;
  }
  char c = Tolower(s[0]);
  if (!strchr("xwbhsdqv", c) || !Isdigit(s[1]))
    return false;
  char *end;
  long n = strtol(s + 1, &end, 10);
  if (n > 31)
    return false;
  r->num = n;
  switch (c) {
  case 'x': r->kind = RK_X; break;
  case 'w': r->kind = RK_W; break;
  case 'b': r->kind = RK_B; break;
  case 'h': r->kind = RK_H; break;
  case 's': r->kind = RK_S; break;
  case 'd': r->kind = RK_D; break;
  case 'q': r->kind = RK_Q; break;
  case 'v': r->kind = RK_V; break;
  }
  if ((c == 'x' || c == 'w') && n > 30)
    return false;
  if (c == 'v') {
    if (*end != '.')
      return *end == '\0';
    end++;
    int i = 0;
    while (Isalnum(*end) && i < 7)
      r->arr[i++] = Tolower(*end++);
    r->arr[i] = '\0';
    if (*end == '[') {
      r->kind = RK_VE;
      r->index = strtol(end + 1, &end, 10);
      if (*end != ']')
        return false;
      end++;
    }
    return *end == '\0';
  }
  return *end == '\0';
}

RelExpr parse_relexpr(const char *s) {
  RelExpr r = {0};
  s = skip_space(s);
  if (*s == '#')
    s = skip_space(s + 1);
  if (*s == ':') {
    const char *q = strchr(s + 1, ':');
    if (!q || q - s - 1 >= (int)sizeof(r.mod))
      asm_error("bad relocation operator: '%s'", s);
    memcpy(r.mod, s + 1, q - s - 1);
    for (char *c = r.mod; *c; c++)
      *c = Tolower(*c);
    s = q + 1;
  }
  r.e = parse_expr_all(s);
  return r;
}

bool parse_shift(const char *s, Shift *sh) {
  static const char *const names[] = {"lsl", "lsr", "asr", "ror"};
  static const char *const ext[] = {"uxtb", "uxth", "uxtw", "uxtx",
                                    "sxtb", "sxth", "sxtw", "sxtx"};
  s = skip_space(s);
  *sh = (Shift){.kind = SH_NONE};
  for (int i = 0; i < 4; i++) {
    size_t n = strlen(names[i]);
    if (!strncasecmp(s, names[i], n) && (s[n] == ' ' || s[n] == '\t' || s[n] == '#')) {
      sh->kind = i;
      sh->amount = parse_imm(s + n);
      sh->has_amount = true;
      return true;
    }
  }
  for (int i = 0; i < 8; i++) {
    size_t n = strlen(ext[i]);
    if (!strncasecmp(s, ext[i], n) && (s[n] == '\0' || s[n] == ' ' || s[n] == '\t' || s[n] == '#')) {
      sh->kind = EX_UXTB + i;
      const char *q = skip_space(s + n);
      if (*q) {
        sh->amount = parse_imm(q);
        sh->has_amount = true;
      }
      return true;
    }
  }
  return false;
}

// 条件コード
int parse_cond(const char *s) {
  static const char *const names[] = {"eq", "ne", "hs", "lo", "mi", "pl", "vs", "vc",
                                      "hi", "ls", "ge", "lt", "gt", "le", "al", "nv"};
  for (int i = 0; i < 16; i++)
    if (!strcasecmp(s, names[i]))
      return i;
  if (!strcasecmp(s, "cs"))
    return 2;
  if (!strcasecmp(s, "cc"))
    return 3;
  return -1;
}

bool parse_mem(const char *s, Mem *m) {
  *m = (Mem){.mode = AM_OFFSET};
  s = skip_space(s);
  if (*s != '[')
    return false;
  const char *close = strrchr(s, ']');
  if (!close)
    asm_error("expected ']'");
  char *inner = tmp_strndup(s + 1, close - s - 1);
  const char *after = skip_space(close + 1);
  char *parts[MAX_OPS];
  int n = split_operands(inner, parts);
  if (n < 1)
    asm_error("empty memory operand");
  m->base = need_gpr_sp(parts[0]);
  if (!is64(&m->base))
    asm_error("base register must be 64-bit");
  if (n >= 2) {
    Reg idx;
    if (parse_reg(parts[1], &idx) && is_gpr(&idx)) {
      m->mode = AM_REG;
      m->index = idx;
      m->shift = (Shift){.kind = SH_NONE};
      if (n >= 3 && !parse_shift(parts[2], &m->shift))
        asm_error("bad index shift: '%s'", parts[2]);
    } else {
      const char *q = skip_space(parts[1]);
      if (*q == '#')
        q = skip_space(q + 1);
      if (*q == ':') {
        m->mode = AM_RELOC;
        m->rel = parse_relexpr(q);
      } else {
        m->imm = parse_imm(parts[1]);
      }
    }
  }
  if (*after == '!') {
    if (m->mode != AM_OFFSET)
      asm_error("bad pre-index addressing");
    m->mode = AM_PRE;
  } else if (*after) {
    asm_error("junk after memory operand: '%s'", after);
  }
  return true;
}
