// コード生成: 呼び出し規約（AAPCS64）と実行時ライブラリの呼び出し

#include "../gen_int.h"

//
// 呼び出し規約（AAPCS64）
//

// HFA（AAPCS64 5.9.5 節「Homogeneous Aggregates」）なら、メンバーの型と数を返す
static bool hfa_walk(Type *ty, TypeKind *base, int *cnt) {
  switch (ty->kind) {
  case TY_FLOAT:
  case TY_DOUBLE:
  case TY_LDOUBLE:
    if (*base == TY_VOID)
      *base = ty->kind;
    else if (*base != ty->kind)
      return false;
    return ++*cnt <= 4;
  case TY_ARRAY:
    for (int64_t i = 0; i < ty->array_len; i++)
      if (!hfa_walk(ty->base, base, cnt))
        return false;
    return true;
  case TY_STRUCT:
    for (Member *mem = ty->members; mem; mem = mem->next) {
      if (mem->is_bitfield)
        return false;
      if (!hfa_walk(mem->ty, base, cnt))
        return false;
    }
    return true;
  case TY_UNION: {
    int start = *cnt, max = start;
    for (Member *mem = ty->members; mem; mem = mem->next) {
      if (mem->is_bitfield)
        return false;
      *cnt = start;
      if (!hfa_walk(mem->ty, base, cnt))
        return false;
      max = MAX(max, *cnt);
    }
    *cnt = max;
    return true;
  }
  }
  return false;
}

static bool is_hfa(Type *ty, int *cnt, int *elem_sz) {
  if (ty->kind != TY_STRUCT && ty->kind != TY_UNION)
    return false;
  TypeKind base = TY_VOID;
  int n = 0;
  if (!hfa_walk(ty, &base, &n) || n == 0)
    return false;
  int esz = base == TY_FLOAT ? 4 : base == TY_DOUBLE ? 8 : 16;
  if (ty->size != n * esz)
    return false;
  *cnt = n;
  *elem_sz = esz;
  return true;
}

ArgInfo gen_classify(Type *ty) {
  switch (ty->kind) {
  case TY_FLOAT:
  case TY_DOUBLE:
  case TY_LDOUBLE:
    return (ArgInfo){.cls = AC_FP, .nreg = 1, .elem_sz = ty->size};
  case TY_STRUCT:
  case TY_UNION: {
    int n, esz;
    if (is_hfa(ty, &n, &esz))
      return (ArgInfo){.cls = AC_HFA, .nreg = n, .elem_sz = esz};
    if (ty->size > 16)
      return (ArgInfo){.cls = AC_REF, .nreg = 1};
    return (ArgInfo){.cls = AC_GP, .nreg = (ty->size + 7) / 8, .align16 = ty->align >= 16};
  }
  case TY_BITINT:
    if (ty->bit_cnt > 128)
      return (ArgInfo){.cls = AC_REF, .nreg = 1};
    if (ty->bit_cnt > 64)
      return (ArgInfo){.cls = AC_GP, .nreg = 2, .align16 = true};
    return (ArgInfo){.cls = AC_GP, .nreg = 1};
  }
  return (ArgInfo){.cls = AC_GP, .nreg = 1};
}

bool va_arg_need_copy(Type *ty) {
  // HFA のメンバーは、レジスタ保存領域で 16 バイトごとに離れているので組み立て直す
  ArgInfo ai = gen_classify(ty);
  return ai.cls == AC_HFA && ai.nreg > 1;
}

bool bitint_rtn_need_copy(size_t width) {
  return width > 128;
}

// 引数の渡し方を決める（AAPCS64 6.8.2 節「Parameter passing rules」）。
// var->arg_reg、pass_by_stack、pass_by_ref、stack_offset を設定し、スタックで渡す量を返す。
// Linux の AAPCS64 では、可変長引数も名前付きの引数と同じ規則で渡す
int calling_convention(Obj *var, int *gp_count, int *fp_count) {
  int stack = 0;
  int gp = *gp_count, fp = *fp_count;
  for (; var; var = var->param_next) {
    Type *ty = var->ty;
    var->pass_by_stack = false;
    var->pass_by_ref = false;
    var->arg_reg = -1;

    if ((ty->kind == TY_STRUCT || ty->kind == TY_UNION) && ty->size == 0) {
      var->is_zero_sized_arg = true;
      continue;
    }

    ArgInfo ai = gen_classify(ty);
    int64_t stk_sz = align_to(ty->size, 8);
    int stk_align = ty->align >= 16 ? 16 : 8;

    switch (ai.cls) {
    case AC_FP:
    case AC_HFA:
      if (fp + ai.nreg <= FP_MAX) {
        var->arg_reg = fp;
        fp += ai.nreg;
        continue;
      }
      fp = FP_MAX;
      break;
    case AC_REF:
      var->pass_by_ref = true;
      if (gp < GP_MAX) {
        var->arg_reg = gp++;
        continue;
      }
      stk_sz = 8;
      stk_align = 8;
      break;
    case AC_GP:
      if (ai.align16)
        gp = align_to(gp, 2);
      if (gp + ai.nreg <= GP_MAX) {
        var->arg_reg = gp;
        gp += ai.nreg;
        continue;
      }
      gp = GP_MAX;
      break;
    }
    if (!var->pass_by_ref)
      var->pass_by_stack = true;
    stack = align_to(stack, stk_align);
    var->stack_offset = stack;
    stack += stk_sz;
  }
  *gp_count = gp;
  *fp_count = fp;
  return align_to(stack, 8);
}

//
// 実行時ライブラリの呼び出し
//

// _BitInt の実行時ライブラリ関数の Obj（コンパイルごとに作り直す）
TLS HashMap bitint_fn_map;

void gen_bitint_builtin_call2(const char *fn) {
  HashEntry *ent = hashmap_get_or_insert(&bitint_fn_map, fn, strlen(fn));
  Obj *var = ent->val;
  if (!var) {
    var = ent->val = get_symbol_var(fn);
    if (!var)
      error("missing builtin function %s", fn);
  }
  push_ref(var);
  gen_libcall(fn);
}

void gen_bitint_builtin_call(NodeKind kind) {
  static const char *const fn[] = {
    [ND_NEG] = "__slimcc_bitint_neg",       [ND_BITNOT] = "__slimcc_bitint_bitnot",
    [ND_BITAND] = "__slimcc_bitint_bitand", [ND_BITOR] = "__slimcc_bitint_bitor",
    [ND_BITXOR] = "__slimcc_bitint_bitxor", [ND_SHL] = "__slimcc_bitint_shl",
    [ND_SHR] = "__slimcc_bitint_shr",       [ND_SAR] = "__slimcc_bitint_shr",
    [ND_ADD] = "__slimcc_bitint_add",       [ND_SUB] = "__slimcc_bitint_sub",
    [ND_MUL] = "__slimcc_bitint_mul",       [ND_DIV] = "__slimcc_bitint_div",
    [ND_REM] = "__slimcc_bitint_div",
  };
  gen_bitint_builtin_call2(fn[kind]);
}
