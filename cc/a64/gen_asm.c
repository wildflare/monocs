// コード生成: インラインアセンブリ（GNU 拡張）

#include "../gen_int.h"

//
// インラインアセンブリ（GNU 拡張）
//

typedef struct {
  bool out, inout, early;
  bool r, w, m, imm, zero, any;
  int match;
} AsmCons;

static AsmCons parse_asm_cons(Token *tok) {
  AsmCons c = {.match = -1};
  for (const char *p = tok->str; *p; p++) {
    switch (*p) {
    case '=': c.out = true; break;
    case '+': c.inout = true; break;
    case '&': c.early = true; break;
    case 'r': c.r = true; break;
    case 'w':
    case 'x':
    case 'y': c.w = true; break;
    case 'm':
    case 'Q':
    case 'o':
    case 'V': c.m = true; break;
    case 'i':
    case 'n':
    case 'I':
    case 'J':
    case 'K':
    case 'L':
    case 'M':
    case 'N': c.imm = true; break;
    case 'Z': c.zero = true; break;
    case 'g': c.r = c.m = c.imm = true; break;
    case 'X': c.any = true; break;
    default:
      if (Isdigit(*p))
        c.match = strtol(p, (char **)&p, 10), p--;
      break;
    }
  }
  return c;
}

static bool is_asm_lvalue(Node *node) {
  switch (node->kind) {
  case ND_VAR:
  case ND_DEREF:
  case ND_MEMBER: return true;
  }
  return false;
}

void prepare_inline_asm(Node *node) {
  int n_out = 0;
  for (AsmParam *ap = node->gasm.outputs; ap; ap = ap->next, n_out++) {
    AsmCons c = parse_asm_cons(ap->constraint);
    if (!c.out && !c.inout)
      error_tok(ap->constraint, "output operand constraint lacks '='");
    if (is_bitfield(ap->arg))
      error_tok(ap->arg->tok, "bit-field in asm output is not supported");
    ap->is_inout = c.inout;
    ap->is_early_clobber = c.early;
    ap->ptr = new_lvar(pointer_to(ap->arg->ty));
    if (c.r || c.w || c.any) {
      ap->kind = ASMOP_REG;
      ap->is_fp_reg = c.w && !c.r;
    } else if (c.m) {
      ap->kind = ASMOP_MEM;
    } else {
      error_tok(ap->constraint, "unsupported asm output constraint");
    }
  }

  for (AsmParam *ap = node->gasm.inputs; ap; ap = ap->next) {
    AsmCons c = parse_asm_cons(ap->constraint);
    int64_t val;

    // レジスタで渡す配列・関数は、ポインタに変換する
    if (!c.m || c.r || c.w || c.match >= 0)
      ptr_convert(&ap->arg);

    if (c.match >= 0) {
      if (c.match >= n_out)
        error_tok(ap->constraint, "matching constraint references an invalid operand");
      AsmParam *out = node->gasm.outputs;
      for (int i = 0; i < c.match; i++)
        out = out->next;
      if (out->kind != ASMOP_REG)
        error_tok(ap->constraint, "matching constraint for a memory operand is not supported");
      ap->match = out;
      ap->kind = ASMOP_REG;
      ap->is_fp_reg = out->is_fp_reg;
      ap->var = new_lvar(ap->arg->ty);
      continue;
    }
    if ((c.imm || c.zero) && is_integer(ap->arg->ty) && is_const_expr(ap->arg, &val) &&
        (c.imm || val == 0)) {
      ap->kind = ASMOP_NUM;
      ap->val = val;
      ap->use_zero_reg = c.zero && val == 0;
      continue;
    }
    if (c.r || c.w || c.any || (c.zero && !c.m)) {
      ap->kind = ASMOP_REG;
      ap->is_fp_reg = c.w && !c.r;
      ap->var = new_lvar(ap->arg->ty);
      continue;
    }
    if (c.m) {
      ap->kind = ASMOP_MEM;
      if (is_asm_lvalue(ap->arg))
        ap->ptr = new_lvar(pointer_to(ap->arg->ty));
      else
        ap->var = new_lvar(ap->arg->ty);
      continue;
    }
    error_tok(ap->constraint, "unsupported asm input constraint");
  }
}

// レジスタ名（x0、w0、v0、q0、d0、s0、h0、b0、fp、lr）を番号にする。SIMD は ASM_FP_BASE から
int asm_reg_no(const char *name, Token *tok) {
  if (!strcmp(name, "fp"))
    return 29;
  if (!strcmp(name, "lr"))
    return 30;
  char *end;
  if ((name[0] == 'x' || name[0] == 'w') && Isdigit(name[1])) {
    long n = strtol(name + 1, &end, 10);
    if (!*end && n <= 30)
      return n;
  }
  if (strchr("vqdshb", name[0]) && Isdigit(name[1])) {
    long n = strtol(name + 1, &end, 10);
    if (!*end && n <= 31)
      return ASM_FP_BASE + n;
  }
  if (tok)
    error_tok(tok, "unknown register name '%s'", name);
  return -1;
}

static void asm_load(AsmParam *ap, const char *base, int64_t ofs) {
  Type *ty = ap->arg->ty;
  char buf[STRBUF_SZ];
  int sz = ty->size;
  if (ap->reg >= ASM_FP_BASE) {
    if (sz != 4 && sz != 8 && sz != 16)
      error_tok(ap->arg->tok, "invalid operand size for an SIMD register");
    Printftn("ldr %s, %s", freg(ap->reg - ASM_FP_BASE, sz), mem_op(buf, ofs, base, sz, "x17"));
    return;
  }
  if (sz != 1 && sz != 2 && sz != 4 && sz != 8)
    error_tok(ap->arg->tok, "invalid operand size for a general register");
  bool is_unsigned = !is_integer(ty) || ty->is_unsigned;
  Printftn("%s %s, %s", ld_ins(sz, is_unsigned), gp_of(xreg[ap->reg], sz),
           mem_op(buf, ofs, base, sz, "x17"));
}

static void asm_store(AsmParam *ap, const char *base) {
  Type *ty = ap->arg->ty;
  int sz = ty->size;
  if (ap->reg >= ASM_FP_BASE)
    Printftn("str %s, [%s]", freg(ap->reg - ASM_FP_BASE, sz), base);
  else
    Printftn("%s %s, [%s]", st_ins(sz), gp_of(xreg[ap->reg], sz), base);
}

TLS AsmParam *asm_ops[64];
TLS int asm_ops_cnt;
TLS int asm_labels_start;

// asm goto に出力があるとき、ラベルへの分岐は中継ラベル（出力を書き戻してから飛ぶ）に向ける
TLS int64_t asm_goto_tramp;

static int asm_label_index(AsmParam *ap) {
  for (int i = asm_labels_start; i < asm_ops_cnt; i++)
    if (asm_ops[i] == ap)
      return i - asm_labels_start;
  internal_error();
}

static AsmParam *asm_find_op(const char **rest, const char *p, bool is_label, Token *tok) {
  if (*p == '[') {
    p++;
    for (int i = 0; i < asm_ops_cnt; i++) {
      Token *name = is_label ? (i >= asm_labels_start ? asm_ops[i]->arg->tok : NULL)
                             : asm_ops[i]->name;
      if (name && !strncmp(p, name->loc, name->len) && p[name->len] == ']') {
        *rest = p + name->len + 1;
        return asm_ops[i];
      }
    }
  } else if (Isdigit(*p)) {
    char *end;
    long idx = strtol(p, &end, 10);
    *rest = end;
    if (idx < asm_ops_cnt)
      return asm_ops[idx];
  }
  error_tok(tok, "asm operand not found");
}

void asm_body(Node *node, int64_t uniq) {
  Token *tok = node->gasm.str_tok;
  const char *p = tok->str;
  Printsts("");
  while (*p) {
    if (*p != '%') {
      if (*p == '\n')
        Printsts("\n\t");
      else
        fputc(*p, output_file);
      p++;
      continue;
    }
    p++;
    if (*p == '%') {
      fputc('%', output_file);
      p++;
      continue;
    }
    if (*p == '=') {
      Printf("%" PRIi64, uniq);
      p++;
      continue;
    }

    char mod = 0;
    if (strchr("wxsdqhbcalz", *p) && (p[1] == '[' || Isdigit(p[1])))
      mod = *p++;

    AsmParam *ap = asm_find_op(&p, p, mod == 'l', tok);

    if (mod == 'l') {
      if (asm_goto_tramp)
        Printf(".L.asm_goto.%" PRIi64 ".%d", asm_goto_tramp, asm_label_index(ap));
      else
        Printf(".L.jmp.%" PRIi64, ap->arg->jmp.target->lbl.id);
      continue;
    }
    switch (ap->kind) {
    case ASMOP_NUM:
      if (ap->use_zero_reg && mod != 'c')
        Printf("%s", mod == 'w' ? "wzr" : "xzr");
      else
        Printf("%" PRIi64, ap->val);
      continue;
    case ASMOP_MEM:
      Printf("[%s]", xreg[ap->reg]);
      continue;
    case ASMOP_REG:
      if (ap->reg >= ASM_FP_BASE) {
        int n = ap->reg - ASM_FP_BASE;
        if (mod && strchr("sdqhb", mod))
          Printf("%c%d", mod, n);
        else
          Printf("v%d", n);
      } else {
        Printf("%s", mod == 'w' ? wreg[ap->reg] : xreg[ap->reg]);
      }
      continue;
    }
    internal_error();
  }
  Printssn("");
}

// 1. オペランドを評価して一時変数に置き、asm_ops に並べる
static void asm_eval_operands(Node *node) {
  asm_ops_cnt = 0;
  for (AsmParam *ap = node->gasm.outputs; ap; ap = ap->next) {
    gen_addr(ap->arg);
    store_s(ap->ptr->ty, ap->ptr->ofs, ap->ptr->ptr);
    asm_ops[asm_ops_cnt++] = ap;
  }
  for (AsmParam *ap = node->gasm.inputs; ap; ap = ap->next) {
    if (ap->kind == ASMOP_MEM && ap->ptr) {
      gen_addr(ap->arg);
      store_s(ap->ptr->ty, ap->ptr->ofs, ap->ptr->ptr);
    } else if (ap->var) {
      gen_var_assign(ap->var, ap->arg);
    }
    asm_ops[asm_ops_cnt++] = ap;
  }
  asm_labels_start = asm_ops_cnt;
  for (AsmParam *ap = node->gasm.labels; ap; ap = ap->next)
    asm_ops[asm_ops_cnt++] = ap;
}

// 壊すと書かれたレジスタ（clobber。"cc"・"memory" と知らない名前は飛ばす）に印を付ける
void asm_clobbers(Node *node, bool clobber[64]) {
  Token *start = node->gasm.clobbers;
  if (!start)
    return;
  for (Token *t = start; t->kind != TK_COLON && t->kind != TK_COLON2 && t->kind != TK_RPAREN; t = t->next) {
    if (t != start)
      t = skip_tk(t, TK_COMMA);
    int r = equal(t, "\"cc\"") || equal(t, "\"memory\"") ? -1 : asm_reg_no(t->str, NULL);
    if (r >= 0)
      clobber[r] = true;
  }
}

// 2. 使えないレジスタ（クロバー、x16〜x30、v8〜v15）を除いてレジスタを割り当てる
static void asm_assign_regs(Node *node, bool clobber[64]) {
  bool used[64] = {0};
  for (int i = 16; i <= 30; i++)
    used[i] = true;
  for (int i = 8; i <= 15; i++)
    used[ASM_FP_BASE + i] = true;

  asm_clobbers(node, clobber);
  for (int i = 0; i < 64; i++)
    used[i] |= clobber[i];

  static const int gp_pool[] = {9, 10, 11, 12, 13, 14, 15, 2, 3, 4, 5, 6, 7, 1, 0};
  static const int fp_pool[] = {16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31,
                                2,  3,  4,  5,  6,  7,  1,  0};

  for (int i = 0; i < asm_labels_start; i++) {
    AsmParam *ap = asm_ops[i];
    if (ap->kind == ASMOP_NUM)
      continue;
    if (ap->match) {
      ap->reg = ap->match->reg;
      continue;
    }
    // ローカルのレジスタ変数（register long x asm("x8") など）は、そのレジスタを使う
    if (ap->kind == ASMOP_REG && ap->arg->kind == ND_VAR && ap->arg->m.var->asm_name &&
        ap->arg->m.var->kind == OBJ_LOCAL) {
      ap->reg = asm_reg_no(ap->arg->m.var->asm_name, ap->arg->tok);
      used[ap->reg] = true;
      continue;
    }
    bool fp = ap->kind == ASMOP_REG && ap->is_fp_reg;
    const int *pool = fp ? fp_pool : gp_pool;
    int n = fp ? sizeof(fp_pool) / sizeof(*fp_pool) : sizeof(gp_pool) / sizeof(*gp_pool);
    int base = fp ? ASM_FP_BASE : 0;
    ap->reg = -1;
    for (int j = 0; j < n; j++) {
      if (!used[base + pool[j]]) {
        ap->reg = base + pool[j];
        used[ap->reg] = true;
        break;
      }
    }
    if (ap->reg < 0)
      error_tok(node->tok, "too many asm operands");
  }
}

// 3. asm が壊す呼び出し先保存レジスタ（x19〜x28、d8〜d15）を退避する。返すのは数
static int asm_save_regs(const bool clobber[64], int saved[32]) {
  int n_saved = 0;
  for (int r = 19; r <= 28; r++)
    if (clobber[r])
      saved[n_saved++] = r;
  for (int r = 8; r <= 15; r++)
    if (clobber[ASM_FP_BASE + r])
      saved[n_saved++] = ASM_FP_BASE + r;
  for (int i = 0; i < n_saved; i++) {
    if (saved[i] >= ASM_FP_BASE)
      Printftn("str d%d, [sp, #-16]!", saved[i] - ASM_FP_BASE);
    else
      Printftn("str %s, [sp, #-16]!", xreg[saved[i]]);
  }
  return n_saved;
}

// 4. オペランドをレジスタに読み込む
static void asm_load_operands(Node *node) {
  char buf[STRBUF_SZ];
  for (AsmParam *ap = node->gasm.outputs; ap; ap = ap->next) {
    Printftn("ldr x16, %s", mem_op(buf, ap->ptr->ofs, ap->ptr->ptr, 8, "x17"));
    if (ap->kind == ASMOP_MEM)
      Printftn("mov %s, x16", xreg[ap->reg]);
    else if (ap->is_inout)
      asm_load(ap, "x16", 0);
  }
  for (AsmParam *ap = node->gasm.inputs; ap; ap = ap->next) {
    if (ap->kind == ASMOP_REG) {
      pin_var(ap->var);
      asm_load(ap, ap->var->ptr, ap->var->ofs);
    } else if (ap->kind == ASMOP_MEM) {
      if (ap->ptr)
        Printftn("ldr %s, %s", xreg[ap->reg], mem_op(buf, ap->ptr->ofs, ap->ptr->ptr, 8, "x17"));
      else {
        pin_var(ap->var);
        add_imm(xreg[ap->reg], ap->var->ptr, ap->var->ofs);
      }
    }
  }
}

// 退避したレジスタを戻してから、出力を書き戻す（lvar_ptr が x19 のこともあるため）
static void asm_finish(Node *node, const int *saved, int n_saved) {
  char buf[STRBUF_SZ];
  for (int i = n_saved - 1; i >= 0; i--) {
    if (saved[i] >= ASM_FP_BASE)
      Printftn("ldr d%d, [sp], #16", saved[i] - ASM_FP_BASE);
    else
      Printftn("ldr %s, [sp], #16", xreg[saved[i]]);
  }
  for (AsmParam *ap = node->gasm.outputs; ap; ap = ap->next) {
    if (ap->kind != ASMOP_REG)
      continue;
    Printftn("ldr x16, %s", mem_op(buf, ap->ptr->ofs, ap->ptr->ptr, 8, "x17"));
    asm_store(ap, "x16");
  }
}

void gen_asm(Node *node) {
  if (is_plain_asm(node)) {
    Printftn("%s", node->gasm.str_tok->str);
    return;
  }

  bool clobber[64] = {0};
  int saved[32];
  asm_eval_operands(node);
  clobber_all_regs();
  asm_assign_regs(node, clobber);
  int n_saved = asm_save_regs(clobber, saved);
  asm_load_operands(node);

  // 5. 本体
  bool tramp = node->gasm.labels && (node->gasm.outputs || n_saved);
  asm_goto_tramp = tramp ? count() : 0;
  int64_t tramp_id = asm_goto_tramp;
  asm_body(node, count());
  asm_goto_tramp = 0;

  // 6. 退避したレジスタを戻し、出力を書き戻す（asm_finish）。asm goto では、ラベルへ飛ぶ経路ごとにも同じことをする
  int n_paths = 1;
  if (tramp)
    for (AsmParam *ap = node->gasm.labels; ap; ap = ap->next)
      n_paths++;

  for (int path = 0; path < n_paths; path++) {
    if (path > 0)
      Printfsn(".L.asm_goto.%" PRIi64 ".%d:", tramp_id, path - 1);
    asm_finish(node, saved, n_saved);
    if (path == 0) {
      if (tramp)
        Printftn("b .L.asm_goto_end.%" PRIi64, tramp_id);
    } else {
      AsmParam *lbl = asm_ops[asm_labels_start + path - 1];
      Printftn("b .L.jmp.%" PRIi64, lbl->arg->jmp.target->lbl.id);
    }
  }
  if (tramp)
    Printfsn(".L.asm_goto_end.%" PRIi64 ":", tramp_id);
}
