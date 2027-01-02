// コード生成: 比較と条件分岐

#include "../gen_int.h"

//
// 比較と条件分岐
//
bool is_cmp(Node *node) {
  switch (node->kind) {
  case ND_EQ:
  case ND_NE:
  case ND_LT:
  case ND_LE:
  case ND_GT:
  case ND_GE: return true;
  }
  return false;
}

bool is_int_arith(Node *node) {
  switch (node->kind) {
  case ND_ADD:
  case ND_SUB:
  case ND_MUL:
  case ND_DIV:
  case ND_REM:
  case ND_NEG:
  case ND_BITNOT:
  case ND_BSWAP:
  case ND_RBIT:
  case ND_CLZ:
  case ND_BITAND:
  case ND_BITOR:
  case ND_BITXOR:
  case ND_SHL:
  case ND_SHR:
  case ND_SAR:    return true;
  }
  return false;
}

bool is_fp_arith(Node *node) {
  switch (node->kind) {
  case ND_ADD:
  case ND_SUB:
  case ND_MUL:
  case ND_DIV:
  case ND_NEG: return true;
  }
  return false;
}

static NodeKind flip_cmp(NodeKind kind) {
  switch (kind) {
  case ND_EQ: return ND_NE;
  case ND_NE: return ND_EQ;
  case ND_LT: return ND_GE;
  case ND_LE: return ND_GT;
  case ND_GT: return ND_LE;
  case ND_GE: return ND_LT;
  }
  internal_error();
}

// 整数の比較の条件コード
const char *cmp_cc(NodeKind kind, bool is_unsigned) {
  switch (kind) {
  case ND_EQ: return "eq";
  case ND_NE: return "ne";
  case ND_LT: return is_unsigned ? "lo" : "lt";
  case ND_LE: return is_unsigned ? "ls" : "le";
  case ND_GT: return is_unsigned ? "hi" : "gt";
  case ND_GE: return is_unsigned ? "hs" : "ge";
  }
  internal_error();
}

// 浮動小数点の比較（fcmp）の条件コード。NaN（順序なし）では EQ〜GE が偽、NE が真になる
const char *fcmp_cc(NodeKind kind) {
  switch (kind) {
  case ND_EQ: return "eq";
  case ND_NE: return "ne";
  case ND_LT: return "mi";
  case ND_LE: return "ls";
  case ND_GT: return "gt";
  case ND_GE: return "ge";
  }
  internal_error();
}

// 条件式を簡単にする（x86-64 版と同じ）。! を数えて flip に、
// 「(副作用のある式) && 0」のように結果が定数になるときは is_void を立てて、評価だけする式を返す
Node *bool_expr_opt(Node *node, bool *flip, bool *is_void) {
  Node *boolexpr = NULL;
  bool has_not = false;
  *is_void = false;
  bool boolexpr_has_not = false;

  for (;;) {
    switch (node->kind) {
    case ND_NOT:
      has_not = !has_not;
      node = node->m.lhs;
      continue;
    case ND_LOGOR:
    case ND_LOGAND: {
      int64_t val;
      if (is_const_expr(node->m.rhs, &val)) {
        if (val == (node->kind == ND_LOGAND)) {
          node = node->m.lhs;
          continue;
        }
        *is_void = true;
        *flip = (node->kind == ND_LOGOR) ^ has_not;
        return node->m.lhs;
      }
    }
      // fallthrough
    case ND_EQ:
    case ND_NE:
    case ND_LT:
    case ND_LE:
    case ND_GT:
    case ND_GE:
      *flip = has_not;
      return node;
    }
    if (node->ty->kind == TY_BOOL) {
      boolexpr = node;
      boolexpr_has_not = has_not;
    }
    if (!(node->kind == ND_CAST && is_gp_ty(node->ty)))
      break;
    node = node->m.lhs;
  }
  if (boolexpr) {
    *flip = boolexpr_has_not;
    return boolexpr;
  }
  return NULL;
}

// 左辺の値を置くレジスタ。レジスタに置いた変数ならそのレジスタ（コピーしない）、
// それ以外は x0 に計算する。buf は名前を入れる場所
const char *gen_lhs_operand(Node *lhs, int sz, char *buf) {
  if (lhs->kind == ND_VAR && lhs->m.var->reg && lhs->m.var->reg < REG_FP_BASE &&
      is_direct_local(lhs)) {
    snprintf(buf, 8, "%s", var_reg_name(lhs->m.var, sz));
    return buf;
  }
  gen_expr(lhs);
  return gp_of("x0", sz);
}

void gen_cond(Node *node, bool jump_cond, const char *jump_label) {
  {
    int64_t val;
    if (is_const_expr(node, &val)) {
      if (val == jump_cond)
        Printftn("b %s", jump_label);
      return;
    }
    bool flip, is_void;
    Node *expr = bool_expr_opt(node, &flip, &is_void);
    if (expr) {
      if (is_void) {
        gen_void_expr(expr);
        if (flip == jump_cond)
          Printftn("b %s", jump_label);
        return;
      }
      node = expr;
      jump_cond ^= flip;
    }
  }

  if (is_cmp(node) && is_gp_ty(node->m.lhs->ty) && is_simple_gp_operand(node->m.rhs)) {
    int sz = node->m.lhs->ty->size == 8 || node->m.lhs->ty->base ? 8 : 4;
    char lbuf[8];
    const char *l = gen_lhs_operand(node->m.lhs, sz, lbuf);
    int64_t imm;
    if (is_imm12_operand(node->m.rhs, &imm)) {
      Printftn("cmp %s, #%" PRIi64, l, imm);
    } else if (node->m.rhs->kind == ND_VAR && node->m.rhs->m.var->reg) {
      Printftn("cmp %s, %s", l, var_reg_name(node->m.rhs->m.var, sz));
    } else {
      load_simple_gp("x1", node->m.rhs);
      Printftn("cmp %s, %s", l, gp_of("x1", sz));
    }
    NodeKind kind = jump_cond ? node->kind : flip_cmp(node->kind);
    Printftn("b.%s %s", cmp_cc(kind, node->m.lhs->ty->is_unsigned), jump_label);
    return;
  }

  if (is_cmp(node) && is_gp_ty(node->m.lhs->ty)) {
    gen_expr(node->m.lhs);
    gen_push();
    gen_expr(node->m.rhs);
    int sz = node->m.lhs->ty->size == 8 || node->m.lhs->ty->base ? 8 : 4;
    const char *op = pop_inreg("x1");
    Printftn("cmp %s, %s", gp_of(op, sz), gp_of("x0", sz));
    NodeKind kind = jump_cond ? node->kind : flip_cmp(node->kind);
    Printftn("b.%s %s", cmp_cc(kind, node->m.lhs->ty->is_unsigned), jump_label);
    return;
  }

  if (node->kind == ND_LOGAND || node->kind == ND_LOGOR) {
    bool short_cond = (node->kind == ND_LOGOR);
    if (short_cond == jump_cond) {
      gen_cond(node->m.lhs, jump_cond, jump_label);
      gen_cond(node->m.rhs, jump_cond, jump_label);
      return;
    }
    char short_label[STRBUF_SZ];
    snprintf(short_label, STRBUF_SZ, ".L.short.%" PRIi64, count());

    gen_cond(node->m.lhs, short_cond, short_label);
    gen_cond(node->m.rhs, short_cond, short_label);
    Printftn("b %s", jump_label);
    Printfsn("%s:", short_label);
    return;
  }

  gen_expr(node);
  // 条件は bool（0 か 1）。関数が返した bool の上位ビットは不定なので下位 8 ビットだけを見る
  Printstn("tst w0, #0xff");
  Printftn("b.%s %s", jump_cond ? "ne" : "eq", jump_label);
}

void gen_logical(Node *node, bool flip) {
  int64_t c = count();
  char short_label[STRBUF_SZ];
  snprintf(short_label, STRBUF_SZ, ".L.short.%" PRIi64, c);
  bool short_cond = (node->kind == ND_LOGOR);

  gen_cond(node->m.lhs, short_cond, short_label);
  gen_cond(node->m.rhs, short_cond, short_label);

  short_cond ^= flip;
  Printftn("mov w0, #%d", short_cond ? 0 : 1);
  Printftn("b .L.fall.%" PRIi64, c);
  Printfsn("%s:", short_label);
  Printftn("mov w0, #%d", short_cond ? 1 : 0);
  Printfsn(".L.fall.%" PRIi64 ":", c);
}
