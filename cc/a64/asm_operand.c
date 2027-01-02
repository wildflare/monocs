// 内蔵アセンブラ（AArch64）: オペランドの読み方（レジスタ、リロケーションの指定、シフト、条件、メモリ）

#include "asm_a64.h"

// レジスタの名前の 1 文字目（x w b h s d q v）→ 種類
static RegKind reg_kind(char c) {
  switch (c) {
  case 'x': return RK_X;
  case 'w': return RK_W;
  case 'b': return RK_B;
  case 'h': return RK_H;
  case 's': return RK_S;
  case 'd': return RK_D;
  case 'q': return RK_Q;
  default: return RK_V;
  }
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
      r->kind = reg_kind(c);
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
  r->kind = reg_kind(c);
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
