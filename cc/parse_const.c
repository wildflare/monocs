// 構文解析: 定数かを調べる・定数の値を取り出す（計算は parse_eval.c・parse_evalfp.c）

#include "parse_int.h"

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
