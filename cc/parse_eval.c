// 構文解析: 整数の定数式

#include "parse_int.h"

int64_t eval_error2(Node *node, const char *fmt, ...) {
  if (eval_recover) {
    *eval_recover = true;
    return 0;
  }
  va_list ap;
  va_start(ap, fmt);
  verror_at_tok(node->tok, fmt, ap);
  va_end(ap);
  cleanup_exit(1);
}

static bool eval_ctx(Node *node, EvalContext *ctx, int64_t *val) {
  bool failed = false;
  bool *prev = eval_recover;
  eval_recover = &failed;

  int64_t v = eval2(node, ctx);
  if (val)
    *val = v;
  eval_recover = prev;
  return !failed;
}

bool eval_non_var_ofs(Node *node, int64_t *ofs) {
  if (node->kind == ND_MEMBER || node->kind == ND_DEREF) {
    EvalContext ctx = {.kind = EV_AGGREGATE, .vspec = EV_ARRAY | EV_ATOMIC | EV_VOLATILE};
    if (eval_ctx(node, &ctx, ofs) && !ctx.var)
      return true;
  }
  return false;
}

static Obj *eval_var_ofs(Node *node, int *ofs, EvalVarSpec vspec) {
  if (node->kind == ND_VAR) {
    if (((vspec & EV_VOLATILE) || !(node->ty->qual & Q_VOLATILE)) &&
        ((vspec & EV_ATOMIC) || !(node->ty->qual & Q_ATOMIC))) {
      *ofs = 0;
      return node->m.var;
    }
    return NULL;
  }
  if (node->kind == ND_MEMBER || node->kind == ND_DEREF) {
    int64_t offset;
    EvalContext ctx = {.kind = EV_AGGREGATE, .vspec = vspec};
    if (eval_ctx(node, &ctx, &offset) && ctx.var) {
      *ofs = offset;
      return ctx.var;
    }
  }
  return NULL;
}

Obj *eval_var(Node *node, int *ofs, bool let_volatile) {
  EvalVarSpec vkind = EV_ARRAY | EV_ATOMIC;
  if (let_volatile)
    vkind |= EV_VOLATILE;
  return eval_var_ofs(node, ofs, vkind);
}

static bool is_constexpr_complit(Node *node, Obj **var) {
  if (node->kind == ND_CHAIN && node->m.rhs->kind == ND_VAR) {
    Obj *v = node->m.rhs->m.var;
    if (v->is_compound_lit && v->constexpr_data) {
      *var = v;
      return true;
    }
  }
  return false;
}

static bool is_non_relo_read(Obj *var, int ofs, int read_sz) {
  for (Relocation *rel = var->rel; rel; rel = rel->next) {
    if ((rel->offset + ty_nullptr->size) <= ofs)
      continue;
    if ((ofs + read_sz) <= rel->offset)
      break;
    return false;
  }
  return true;
}

char *eval_constexpr_data(Node *node) {
  int32_t ofs = 0;
  Obj *var = NULL;

  if (!is_constexpr_complit(node, &var))
    var = eval_var_ofs(node, &ofs, EV_CONSTEXPR);

  if (var && (var->is_string_lit ||
              (is_static_const_var(var) && is_non_relo_read(var, ofs, node->ty->size)))) {
    int32_t access_sz = !is_bitfield(node) ? node->ty->size
                                           : bitfield_footprint(node->m.member);

    if (ofs < 0 || (var->ty->size < (ofs + access_sz)))
      return (char *)eval_error2(node, "constexpr access out of bounds");

    char *data = var->init_data ? var->init_data : var->constexpr_data;
    return data + ofs;
  }
  return (char *)eval_error(node);
}

int64_t eval_sign_extend(Type *ty, int64_t val) {
  switch (ty->size) {
  case 1: return ty->is_unsigned ? (uint8_t)val : (int64_t)(int8_t)val;
  case 2: return ty->is_unsigned ? (uint16_t)val : (int64_t)(int16_t)val;
  case 4: return ty->is_unsigned ? (uint32_t)val : (int64_t)(int32_t)val;
  }
  return val;
}

static int64_t eval_cmp(Node *node) {
  Node *lhs = node->m.lhs;
  Node *rhs = node->m.rhs;

  if (lhs->ty->kind == TY_BITINT) {
    BitBuf *lval = eval_bitint(lhs);
    BitBuf *rval = eval_bitint(rhs);
    if (eval_recover && *eval_recover)
      return free(lval), free(rval), 0;

    int res = eval_bitint_cmp(lhs->ty->bit_cnt, lval, rval, lhs->ty->is_unsigned);
    free(lval), free(rval);

    switch (node->kind) {
    case ND_EQ: return res == 0;
    case ND_NE: return res != 0;
    case ND_LT: return res == 1;
    case ND_LE: return res != 2;
    case ND_GT: return res == 2;
    case ND_GE: return res != 1;
    }
  } else if (is_flonum(lhs->ty)) {
    switch (node->kind) {
    case ND_EQ: return eval_double(lhs) == eval_double(rhs);
    case ND_NE: return eval_double(lhs) != eval_double(rhs);
    case ND_LT: return eval_double(lhs) < eval_double(rhs);
    case ND_LE: return eval_double(lhs) <= eval_double(rhs);
    case ND_GT: return eval_double(lhs) > eval_double(rhs);
    case ND_GE: return eval_double(lhs) >= eval_double(rhs);
    }
  } else if (lhs->ty->is_unsigned) {
    switch (node->kind) {
    case ND_EQ: return (uint64_t)eval(lhs) == (uint64_t)eval(rhs);
    case ND_NE: return (uint64_t)eval(lhs) != (uint64_t)eval(rhs);
    case ND_LT: return (uint64_t)eval(lhs) < (uint64_t)eval(rhs);
    case ND_LE: return (uint64_t)eval(lhs) <= (uint64_t)eval(rhs);
    case ND_GT: return (uint64_t)eval(lhs) > (uint64_t)eval(rhs);
    case ND_GE: return (uint64_t)eval(lhs) >= (uint64_t)eval(rhs);
    }
  } else {
    switch (node->kind) {
    case ND_EQ: return eval(lhs) == eval(rhs);
    case ND_NE: return eval(lhs) != eval(rhs);
    case ND_LT: return eval(lhs) < eval(rhs);
    case ND_LE: return eval(lhs) <= eval(rhs);
    case ND_GT: return eval(lhs) > eval(rhs);
    case ND_GE: return eval(lhs) >= eval(rhs);
    }
  }
  internal_error();
}

// data にあるビットフィールドの値
static int64_t read_bitfield(char *data, Member *mem, bool is_unsigned) {
  uint64_t val = 0;
  if (mem->is_aligned_bitfield) {
    val = read_buf(data, next_pow_of_two(mem->bit_offset + mem->bit_width) / 8);
    val <<= (64 - mem->bit_width - mem->bit_offset);
  } else {
    int pofs = bitfield_footprint(mem) - 1;
    for (int start = pofs; pofs >= !!mem->bit_offset; pofs--) {
      if (pofs != start)
        val <<= 8;
      val |= (uint8_t)data[pofs];
    }
    if (mem->bit_offset) {
      val <<= 8 - mem->bit_offset;
      val |= (uint8_t)*data >> mem->bit_offset;
    }
    val <<= (64 - mem->bit_width);
  }
  if (is_unsigned)
    return (uint64_t)val >> (64 - mem->bit_width);
  return (int64_t)val >> (64 - mem->bit_width);
}

// EV_AGGREGATE: 構造体・配列の中の場所（ctx->var と、そこからの位置）
static int64_t eval_aggregate(Node *node, EvalContext *ctx) {
  Type *ty = node->ty;
  Node *lhs = node->m.lhs;

  if (((ty->qual & Q_ATOMIC) && !(ctx->vspec & EV_ATOMIC)) ||
      ((ty->qual & Q_VOLATILE) && !(ctx->vspec & EV_VOLATILE)))
    return eval_error(node);

  if (node->kind == ND_DEREF) {
    ctx->deref_cnt++;
    return eval2(lhs, ctx);
  }

  if (node->kind == ND_ADDR && ctx->deref_cnt > 0) {
    ctx->deref_cnt--;
    return eval2(lhs, ctx);
  }

  for (Type *t = ty; t && t->kind == TY_ARRAY; t = t->base)
    ctx->deref_cnt--;

  if (ctx->deref_cnt < 0) {
    if (!(ctx->vspec & EV_ARRAY))
      return eval_error(node);
    ctx->vspec -= EV_ARRAY;
    ctx->deref_cnt = 0;
  }

  bool is_agg = ty->kind == TY_ARRAY || ty->kind == TY_STRUCT || ty->kind == TY_UNION;

  if (node->kind == ND_MEMBER && (!ctx->deref_cnt || is_agg))
    return eval2(lhs, ctx) + node->m.member->offset;

  if (node->kind == ND_VAR && (!ctx->deref_cnt && is_agg)) {
    ctx->var = node->m.var;
    return 0;
  }

  if ((ctx->vspec & EV_CONSTEXPR) && is_constexpr_complit(node, &ctx->var))
    return 0;
  return eval_error(node);
}

// EV_LABEL: 番地（大域変数かラベル + 位置）
static int64_t eval_label(Node *node, EvalContext *ctx) {
  if (node->kind == ND_LABEL_VAL) {
    if (!ctx->label && !(fnctx && fnctx->defr_ctx)) {
      ctx->label = node;
      return 0;
    }
    return eval_error(node);
  }
  if (!ctx->var) {
    int ofs;
    Obj *var = NULL;
    if (node->kind == ND_ADDR)
      var = eval_var(node->m.lhs, &ofs, true);
    else if (node->ty->kind == TY_ARRAY || node->ty->kind == TY_FUNC)
      var = eval_var(node, &ofs, true);

    if (var && var->kind == OBJ_GLOBAL) {
      ctx->var = var;
      return ofs;
    }
  }
  return eval(node);
}

// EV_CONST: 番地を含まない定数（offsetof の形と、constexpr の変数の中身も）
static int64_t eval_const(Node *node) {
  Type *ty = node->ty;
  int64_t ofs;
  if (node->kind == ND_ADDR) {
    if (eval_non_var_ofs(node->m.lhs, &ofs))
      return ofs;
  } else if (node->ty->kind == TY_ARRAY) {
    if (eval_non_var_ofs(node, &ofs))
      return ofs;
  }
  if (is_integer(ty) || ty->kind == TY_PTR || ty->kind == TY_NULLPTR) {
    char *data = eval_constexpr_data(node);
    if (data) {
      if (!is_bitfield(node))
        return eval_sign_extend(ty, read_buf(data, ty->size));
      return read_bitfield(data, node->m.member, ty->is_unsigned);
    }
  }
  return eval_error(node);
}

// 割り算
static int64_t eval_div(Node *node) {
  Type *ty = node->ty;
  Node *lhs = node->m.lhs;
  Node *rhs = node->m.rhs;
  int64_t lval = eval(lhs);
  int64_t rval = eval(rhs);
  if (!rval)
    return eval_error2(rhs, "division by zero during constant evaluation");
  if (ty->is_unsigned)
    return (uint64_t)lval / rval;
  if ((lval == INT64_MIN || lval == INT32_MIN) && rval == -1)
    return lval;
  return lval / rval;
}

// 余り
static int64_t eval_rem(Node *node) {
  Type *ty = node->ty;
  Node *lhs = node->m.lhs;
  Node *rhs = node->m.rhs;
  int64_t lval = eval(lhs);
  int64_t rval = eval(rhs);
  if (!rval)
    return eval_error2(rhs, "remainder by zero during constant evaluation");
  if (ty->is_unsigned)
    return (uint64_t)lval % rval;
  if (lval == INT64_MIN && rval == -1)
    return 0;
  return lval % rval;
}

// 論理シフト
static int64_t eval_shr(Node *node) {
  Type *ty = node->ty;
  Node *lhs = node->m.lhs;
  Node *rhs = node->m.rhs;
  int64_t lval = eval(lhs);
  int64_t rval = eval(rhs);
  if (rval < 0 || rval >= ty->size * 8)
    return 0;
  if (ty->size == 4)
    return (uint32_t)lval >> rval;
  return (uint64_t)lval >> rval;
}

// 算術シフト
static int64_t eval_sar(Node *node) {
  Type *ty = node->ty;
  Node *lhs = node->m.lhs;
  Node *rhs = node->m.rhs;
  int64_t lval = eval(lhs);
  int64_t rval = eval(rhs);
  if (rval < 0 || rval >= ty->size * 8)
    return 0;
  if (ty->size == 4)
    return (int32_t)lval >> rval;
  return lval >> rval;
}

// a && b（厳しく調べるときは、使わない b も調べる）
static int64_t eval_logand(Node *node) {
  Node *lhs = node->m.lhs;
  Node *rhs = node->m.rhs;
  int64_t lval = eval(lhs);
  if (!lval) {
    if (eval_strict)
      eval(rhs);
    return 0;
  }
  return eval(rhs);
}

// a || b
static int64_t eval_logor(Node *node) {
  Node *lhs = node->m.lhs;
  Node *rhs = node->m.rhs;
  int64_t lval = eval(lhs);
  if (lval) {
    if (eval_strict)
      eval(rhs);
    return 1;
  }
  return eval(rhs);
}

// 整数・ポインタ・_Bool への変換
static int64_t eval_cast(Node *node, EvalContext *ctx) {
  Type *ty = node->ty;
  Node *lhs = node->m.lhs;
  if (lhs->ty->kind == TY_BITINT) {
    BitBuf *data = eval_bitint(lhs);
    if (eval_recover && *eval_recover)
      return free(data), 0;

    if (ty->kind == TY_BOOL) {
      bool res = eval_bitint_to_bool(lhs->ty->bit_cnt, data);
      free(data);
      return res;
    }
    int64_t ival = data->as64;
    free(data);
    if (lhs->ty->bit_cnt < ty->size * 8) {
      int shft = 64 - lhs->ty->bit_cnt;
      if (lhs->ty->is_unsigned)
        ival = ((uint64_t)ival << shft) >> shft;
      else
        ival = (int64_t)((uint64_t)ival << shft) >> shft;
    }
    return eval_sign_extend(ty, ival);
  }

  if (is_flonum(lhs->ty)) {
    if (ty->kind == TY_BOOL)
      return !!eval_double(lhs);
    if (ty->size == 8 && ty->is_unsigned)
      return (uint64_t)eval_double(lhs);
    return eval_sign_extend(ty, eval_double(lhs));
  }

  if (ty->kind == TY_BOOL && !eval_strict) {
    Node *n = lhs;
    while (n->kind == ND_CAST &&
           n->ty->size == 8 &&
           (n->ty->kind == TY_PTR || is_integer(n->ty)))
      n = n->m.lhs;

    Obj *var = NULL;
    if (n->kind == ND_ADDR && n->m.lhs->kind == ND_VAR)
      var = n->m.lhs->m.var;
    else if (n->kind == ND_VAR && is_decay_ty(n->ty))
      var = n->m.var;

    if (var && !var->is_weak)
      return 1;
  }

  int64_t val = eval2(lhs, ctx);
  if (ty->kind == TY_BOOL)
    return !!val;
  if (is_integer(ty))
    return eval_sign_extend(ty, val);
  return val;
}

int64_t eval2(Node *node, EvalContext *ctx) {
  if (eval_recover && *eval_recover)
    return 0;

  Type *ty = node->ty;
  Node *lhs = node->m.lhs;
  Node *rhs = node->m.rhs;

  switch (node->kind) {
  case ND_ADD: return eval_sign_extend(ty, (uint64_t)eval2(lhs, ctx) + eval2(rhs, ctx));
  case ND_SUB: return eval_sign_extend(ty, (uint64_t)eval2(lhs, ctx) - eval(rhs));
  case ND_MUL: return eval_sign_extend(ty, (uint64_t)eval(lhs) * eval(rhs));
  case ND_DIV:
    return eval_div(node);
  case ND_REM:
    return eval_rem(node);
  case ND_POS:    return eval(lhs);
  case ND_NEG:    return eval_sign_extend(ty, -(uint64_t)eval(lhs));
  case ND_BITAND: return eval(lhs) & eval(rhs);
  case ND_BITOR:  return eval(lhs) | eval(rhs);
  case ND_BITXOR: return eval(lhs) ^ eval(rhs);
  case ND_SHL: {
    int64_t lval = eval(lhs);
    int64_t rval = eval(rhs);
    if (rval < 0 || rval >= ty->size * 8)
      return 0;
    return eval_sign_extend(ty, (uint64_t)lval << rval);
  }
  case ND_SHR:
    return eval_shr(node);
  case ND_SAR:
    return eval_sar(node);
  case ND_EQ:
  case ND_NE:
  case ND_LT:
  case ND_LE:
  case ND_GT:
  case ND_GE: {
    return eval_cmp(node);
  }
  case ND_COND: {
    bool cond = eval(node->ctrl.cond);
    if (eval_strict) {
      int64_t lval = eval2(node->ctrl.then, ctx);
      int64_t rval = eval2(node->ctrl.els, ctx);
      return cond ? lval : rval;
    }
    return cond ? eval2(node->ctrl.then, ctx) : eval2(node->ctrl.els, ctx);
  }
  case ND_NOT:    return !eval(lhs);
  case ND_BITNOT: return eval_sign_extend(ty, ~eval(lhs));
  case ND_BSWAP: {
    uint64_t u = eval(lhs), r = 0;
    for (int i = 0; i < ty->size; i++)
      r = (r << 8) | ((u >> (8 * i)) & 0xff);
    return (int64_t)r;
  }
  case ND_LOGAND:
    return eval_logand(node);
  case ND_LOGOR:
    return eval_logor(node);
  case ND_CAST:
    return eval_cast(node, ctx);
  case ND_NUM: return node->num.val;
  }

  switch (ctx->kind) {
  case EV_AGGREGATE: return eval_aggregate(node, ctx);
  case EV_LABEL:     return eval_label(node, ctx);
  case EV_CONST:     return eval_const(node);
  }
  return eval_error(node);
}

static void chk_bitint_within_64bit(BitBuf *data, Type *ty, Token *tok) {
  clean_bitint(data, ty);

  int64_t cnt = bitint_buffer_size(ty) / 8;

  uint64_t chunk;
  if (!ty->is_unsigned && ((int64_t)(&data->as64)[cnt - 1] < 0))
    chunk = -1;
  else
    chunk = 0;

  for (int64_t i = 1; i < cnt; i++)
    if (chunk != (&data->as64)[i])
      error_tok(tok, "_BitInt constant out of range");
}

bool int_or_trunc_bitint(Node **node, bool chk_narrow) {
  add_type(*node);

  if (is_integer((*node)->ty))
    return true;

  if ((*node)->ty->kind == TY_BITINT) {
    if (chk_narrow && (*node)->ty->bit_cnt > 64) {
      BitBuf *data = NULL;
      if (!is_const_bitint(*node, &data))
        error_tok((*node)->tok, "large _BitInt unsupported here");

      chk_bitint_within_64bit(data, (*node)->ty, (*node)->tok);
      free(data);
    }
    if ((*node)->ty->is_unsigned)
      *node = new_cast(*node, enum_ty[ETY_U64]);
    else
      *node = new_cast(*node, enum_ty[ETY_I64]);
    return true;
  }
  return false;
}

bool is_const_expr(Node *node, int64_t *val) {
  add_type(node);
  bool failed = false;
  bool *prev = eval_recover;
  eval_recover = &failed;

  int64_t v = eval(node);
  if (val)
    *val = v;
  eval_recover = prev;
  return !failed;
}

bool is_const_expr_strict(Node *node, int64_t *val) {
  bool prv = eval_strict;
  eval_strict = true;

  bool res = is_const_expr(node, val);

  eval_strict = prv;
  return res;
}

bool is_const_fp(Node *node, FPVal *fval) {
  bool failed = false;
  bool *prev = eval_recover;
  eval_recover = &failed;

  eval_fp(node, fval);

  eval_recover = prev;
  return !failed;
}

bool is_const_bitint(Node *node, BitBuf **result) {
  bool failed = false;
  bool *prev = eval_recover;
  eval_recover = &failed;

  BitBuf *data = eval_bitint(node);

  eval_recover = prev;

  if (result && !failed)
    *result = data;
  else
    free(data);
  return !failed;
}

bool is_const_bitint_strict(Node *node, BitBuf **result) {
  bool prv = eval_strict;
  eval_strict = true;

  bool res = is_const_bitint(node, result);

  eval_strict = prv;
  return res;
}

bool is_const_zero_bitint(Node *node) {
  BitBuf *val = NULL;
  if (is_const_bitint_strict(node, &val)) {
    bool res = eval_bitint_to_bool(node->ty->bit_cnt, val);
    free(val);
    return !res;
  }
  return false;
}

int64_t const_expr2(Token **rest, Token *tok, Type **ty) {
  Node *node = conditional(rest, tok);
  add_type(node);
  if (ty)
    *ty = node->ty;

  if (is_integer(node->ty))
    return eval(node);

  if (node->ty->kind == TY_BITINT) {
    BitBuf *data = eval_bitint(node);

    chk_bitint_within_64bit(data, node->ty, node->tok);

    int64_t val = data->as64;
    free(data);
    return val;
  }
  error_tok(node->tok, "expression not integer");
}

int64_t const_expr(Token **rest, Token *tok) {
  return const_expr2(rest, tok, NULL);
}
