// 構文解析: 初期化子を読む

#include "parse_int.h"

typedef struct {
  Initializer *init;
  Obj *var;
  Token *end;
  int lvl;
  int init_lvl;
} DesgContext;

static void list_initializer(Token **rest, Token *tok, Initializer *init, int idx);
static void initializer3(Token **rest, Token *tok, Initializer *init, Node *expr);
static void initializer2(Token **rest, Token *tok, Initializer *init);

static void set_init(Initializer *init, int kind) {
  if (init->kind == kind)
    return;
  free_initializers(init);
  init->kind = kind;
}

static void prepare_array_init(Initializer *init, Type *ty) {
  if (init->kind == INIT_LIST)
    return;

  if (init->kind == INIT_NUM_SEQ) {
    Token *t = init->numseq.start;

    init->kind = INIT_LIST;
    init->list.cnt = ty->array_len;
    init->list.data = calloc(init->list.cnt, sizeof(Initializer));

    int32_t i = 0;
    for (; braced_list(&t, &t, i); i++) {
      if (i >= init->list.cnt)
        break;
      init->list.data[i].kind = INIT_TOK;
      init->list.data[i].tok = t;
      init->list.data[i].ty = ty->base;
      t = t->next;
    }
    for (; i < init->list.cnt; i++)
      init->list.data[i].ty = ty->base;
    return;
  }

  if (init->kind == INIT_STR_ARRAY) {
    Token *tok = init->tok;

    init->kind = INIT_LIST;
    init->list.cnt = ty->array_len;
    init->list.data = calloc(init->list.cnt, sizeof(Initializer));

    int32_t len = MIN(init->ty->array_len, tok->ty->array_len);
    int32_t i = 0;
    for (; i < len; i++) {
      int64_t val;
      switch (init->ty->base->size) {
      case 1:  val = ((uint8_t *)tok->str)[i]; break;
      case 2:  val = ((uint16_t *)tok->str)[i]; break;
      case 4:  val = ((uint32_t *)tok->str)[i]; break;
      default: internal_error();
      }
      init->list.data[i].kind = INIT_EXPR;
      init->list.data[i].expr = new_num(val, tok);
      init->list.data[i].ty = ty->base;
    }
    for (; i < init->list.cnt; i++)
      init->list.data[i].ty = ty->base;
    return;
  }

  init->kind = INIT_LIST;
  if (!(init->list.cnt = ty->array_len))
    return;
  init->list.data = calloc(init->list.cnt, sizeof(Initializer));

  for (int i = 0; i < init->list.cnt; i++)
    init->list.data[i].ty = ty->base;
}

static void prepare_struct_init(Initializer *init, Type *ty) {
  if (init->kind == INIT_LIST)
    return;

  int len = 0;
  for (Member *mem = ty->members; mem_iter(&mem); mem = mem->next)
    mem->idx = len++;

  init->kind = INIT_LIST;
  if (!(init->list.cnt = len))
    return;
  init->list.data = calloc(init->list.cnt, sizeof(Initializer));

  for (Member *mem = ty->members; mem_iter(&mem); mem = mem->next) {
    Initializer *child = &init->list.data[mem->idx];

    if (!mem->next && ty->is_flexible) {
      child->ty = mem->ty;
      child->kind = init->is_root ? INIT_FLEX : INIT_FLEX_NESTED;
      break;
    }
    child->ty = mem->ty;
  }
}

static Token *skip_excess_element(Token *tok) {
  if (tok->kind == TK_LCURLY) {
    tok = tok->next;

    bool first = true;
    for (; braced_list(&tok, &tok, !first); first = false)
      tok = skip_excess_element(tok);

    return tok;
  }

  assign(&tok, tok);
  return tok;
}

static Token *skip_excess_scalar(Token *tok) {
  while (consume_tk(&tok, tok, TK_COMMA)) {
    if (tok->kind != TK_RCURLY)
      tok = skip_excess_element(tok);
  }
  return skip_tk(tok, TK_RCURLY);
}

static void string_initializer(Token *tok, Initializer *init) {
  if (tok->ty->base->size != init->ty->base->size)
    error_tok(tok, "array initialization with string of incompatible size");

  if (init->kind == INIT_FLEX)
    init->ty = array_of(init->ty->base, tok->ty->array_len);

  set_init(init, INIT_STR_ARRAY);
  init->tok = tok;
}

static void array_designator(Token **rest, Token *tok, Type *ty, int *begin, int *end) {
  *begin = const_expr(&tok, tok->next);

  if (*begin >= ty->array_len)
    error_tok(tok, "array designator index exceeds array bounds");

  if (tok->kind == TK_DOT3) {
    *end = const_expr(&tok, tok->next);
    if (*end >= ty->array_len)
      error_tok(tok, "array designator index exceeds array bounds");
    if (*end < *begin)
      error_tok(tok, "array designator range [%d, %d] is empty", *begin, *end);
  } else {
    *end = *begin;
  }

  *rest = skip_tk(tok, TK_RBRACK);
}

static Member *struct_designator(Token **rest, Token *tok, Type *ty) {
  if (tok->kind != TK_IDENT)
    error_tok(tok, "expected a field designator");

  Member *mem = get_struct_member(ty, tok);
  if (!mem)
    error_no_member(tok, ty);
  if (mem->name)
    *rest = tok->next;
  return mem;
}

static void designation(Token **rest, Token *tok, Initializer *init, bool post_bracket,
                        DesgContext *ctx) {
  if (tok->kind == TK_LBRACK) {
    if (init->ty->kind != TY_ARRAY)
      error_tok(tok, "array index not in array initializer");

    int begin, end;
    array_designator(&tok, tok, init->ty, &begin, &end);
    prepare_array_init(init, init->ty);

    Token *start = tok;
    if (begin == end || is_const_context()) {
      for (int i = begin; i <= end; i++)
        designation(&tok, start, &init->list.data[i], true, ctx);
    } else {
      ctx = ctx ? ctx : &(DesgContext){0};
      ctx->lvl++;

      for (int i = begin; i <= end; i++) {
        if (ctx->init_lvl != ctx->lvl) {
          designation(&tok, start, &init->list.data[i], true, ctx);

          if (ctx->init)
            continue;
          ctx->init = arena_malloc(&ast_arena, sizeof(Initializer));
          *ctx->init = init->list.data[i];

          ctx->var = new_lvar(init->list.data[i].ty);
          ctx->end = tok;
          ctx->init_lvl = ctx->lvl;
        }
        init->list.data[i].kind = INIT_COPY;
        init->list.data[i].cpy.init = ctx->init;
        init->list.data[i].cpy.var = ctx->var;
      }
      ctx->lvl--;
      tok = ctx->end;
    }

    list_initializer(rest, tok, init, end + 1);
    return;
  }

  if (tok->kind == TK_DOT) {
    if (!(init->ty->kind == TY_STRUCT || init->ty->kind == TY_UNION))
      error_tok(tok, "field designator not in struct or union initializer");

    Member *mem = struct_designator(&tok, tok->next, init->ty);
    prepare_struct_init(init, init->ty);

    if (init->ty->kind == TY_UNION) {
      init->list.union_idx = mem->idx;
      designation(rest, tok, &init->list.data[mem->idx], false, ctx);
    } else {
      designation(&tok, tok, &init->list.data[mem->idx], false, ctx);
      list_initializer(rest, tok, init, mem->idx + 1);
    }
    return;
  }

  if (post_bracket)
    consume_tk(&tok, tok, TK_EQ);
  else
    tok = skip_tk(tok, TK_EQ);

  initializer2(rest, tok, init);
}

static int count_array_init_elements(Token *tok, Type *ty, int i) {
  enter_isolated_scope();

  Initializer dummy = {.ty = ty->base};
  int max = i;

  while (braced_list(&tok, &tok, i)) {
    if (tok->kind == TK_LBRACK) {
      i = const_expr(&tok, tok->next);
      if (tok->kind == TK_DOT3)
        i = const_expr(&tok, tok->next);
      tok = skip_tk(tok, TK_RBRACK);
      designation(&tok, tok, &dummy, true, NULL);
    } else {
      initializer2(&tok, tok, &dummy);
    }

    i++;
    max = MAX(max, i);
  }
  free_initializers(&dummy);
  leave_scope();
  return max;
}

static void aggregate_initializer(Token **rest, Token *tok, Initializer *init, Node *expr,
                                  bool has_brace) {
  if (!has_brace && init->is_root)
    error_tok(tok, "expected initializer list");

  Token *start;
  if (!expr) {
    start = tok;
    list_initializer(&tok, tok, init, 0);
  } else {
    start = NULL;
    initializer3(&tok, tok, &init->list.data[0], expr);

    if (init->ty->kind == TY_UNION)
      init->list.union_idx = 0;
    else
      list_initializer(&tok, tok, init, 1);
  }

  if (has_brace) {
    while (braced_list(&tok, &tok, start != tok)) {
      if (tok->kind == TK_DOT || tok->kind == TK_LBRACK) {
        designation(&tok, tok, init, false, NULL);
        continue;
      }
      tok = skip_excess_element(tok);
    }
  }
  *rest = tok;
}

static void list_initializer(Token **rest, Token *tok, Initializer *init, int idx) {
  for (; idx < init->list.cnt && tok->kind != TK_RCURLY; idx++) {
    Token *tok2 = (idx == 0) ? tok : skip_tk(tok, TK_COMMA);

    if (tok2->kind == TK_RCURLY || tok2->kind == TK_LBRACK || tok2->kind == TK_DOT)
      break;

    initializer2(&tok, tok2, &init->list.data[idx]);

    if (init->ty->kind == TY_UNION) {
      init->list.union_idx = idx;
      break;
    }
  }
  *rest = tok;
}

static bool is_num_seq(Token **rest, Token *tok, int32_t *val) {
  int32_t cnt = 0;
  for (;;) {
    if (tok->kind == TK_PP_NUM || tok->kind == TK_CHAR_LIT) {
      cnt++;
      tok = tok->next;

      if (consume_tk(rest, tok, TK_RCURLY) ||
          (tok->kind == TK_COMMA && consume_tk(rest, tok->next, TK_RCURLY))) {
        *val = cnt;
        return true;
      }

      if (consume_tk(&tok, tok, TK_COMMA))
        continue;
    }
    return false;
  }
}

static void initializer3(Token **rest, Token *tok, Initializer *init, Node *expr) {
  bool has_brace = !expr && consume_tk(&tok, tok, TK_LCURLY);
  if (has_brace && consume_tk(rest, tok, TK_RCURLY)) {
    if (init->kind == INIT_FLEX)
      init->ty = array_of(init->ty->base, 0);
    set_init(init, INIT_NONE);
    return;
  }

  if (init->ty->kind == TY_ARRAY) {
    if (init->kind == INIT_FLEX_NESTED)
      error_tok(tok, "nested initialization of flexible array member");

    if (has_brace && init->kind != INIT_FLEX)
      set_init(init, INIT_NONE);

    if (has_brace && is_numeric(init->ty->base)) {
      int32_t len;
      if (is_num_seq(rest, tok, &len)) {
        if (init->kind == INIT_FLEX)
          init->ty = array_of(init->ty->base, len);

        init->kind = INIT_NUM_SEQ;
        init->numseq.start = tok;
        init->numseq.len = len;
        return;
      }
    }

    if (is_integer(init->ty->base) && init->ty->base->kind != TY_BOOL) {
      if (!expr &&
          !(tok->kind == TK_LBRACK || tok->kind == TK_DOT || tok->kind == TK_LCURLY))
        expr = assign(&tok, tok);

      if (expr && expr->kind == ND_VAR && expr->m.var->is_string_lit) {
        string_initializer(expr->tok, init);
        if (has_brace) {
          consume_tk(&tok, tok, TK_COMMA);
          tok = skip_tk(tok, TK_RCURLY);
        }
        *rest = tok;
        return;
      }
    }
    if (init->kind == INIT_FLEX) {
      int len = count_array_init_elements(tok, init->ty, !!expr);
      init->ty = array_of(init->ty->base, len);
    }
    prepare_array_init(init, init->ty);
    aggregate_initializer(rest, tok, init, expr, has_brace);
    return;
  }

  if ((init->ty->kind == TY_STRUCT && !init->ty->is_complex) || init->ty->kind == TY_UNION) {
    if (has_brace) {
      set_init(init, INIT_NONE);
    } else {
      if (!expr)
        expr = assign(&tok, tok);

      add_type(expr);
      if (is_compatible(expr->ty, init->ty)) {
        set_init(init, INIT_EXPR);
        init->expr = expr;
        *rest = tok;
        return;
      } else if (init->is_root) {
        error_tok(tok, "incompatible types");
      }
    }
    prepare_struct_init(init, init->ty);
    aggregate_initializer(rest, tok, init, expr, has_brace);
    return;
  }

  if (!expr &&
      (tok->kind == TK_PP_NUM || tok->kind == TK_CHAR_LIT) &&
      !is_pp_number_imag(tok) &&
      (tok->next->kind == TK_COMMA ||
       tok->next->kind == TK_RCURLY ||
       tok->next->kind == TK_SEMI)) {
    init->kind = INIT_TOK;
    init->tok = tok;
    tok = tok->next;
  } else {
    int64_t cnt = 0;
    while (consume_tk(&tok, tok, TK_LCURLY))
      cnt++;

    init->kind = INIT_EXPR;
    init->expr = expr ? expr : assign(&tok, tok);

    while (cnt--)
      tok = skip_excess_scalar(tok);
  }
  if (has_brace)
    tok = skip_excess_scalar(tok);

  *rest = tok;
}

static void initializer2(Token **rest, Token *tok, Initializer *init) {
  initializer3(rest, tok, init, NULL);
}

void initializer(Token **rest, Token *tok, Initializer *init, Obj *var) {
  Token *start = tok;
  Type *ty = var->ty;

  if (ty->kind == TY_AUTO) {
    init->kind = INIT_EXPR;
    init->expr = assign(&tok, tok);
    if (tok->kind == TK_COMMA)
      error_tok(tok, "multiple declarators unsupported for type inference");
    *rest = tok;
    ptr_convert(&init->expr);

    if (chk_qual_type(ty->qual, init->expr->ty))
      error_tok(tok, "invalid qualifier for type");
    new_derived_type(ty, ty->qual, init->expr->ty);
    init->ty = ty;
    return;
  }

  init->ty = ty;
  init->is_root = true;
  if (ty->kind == TY_ARRAY && ty->size < 0)
    init->kind = INIT_FLEX;

  initializer2(rest, tok, init);

  chk_incomplete(init->ty, start);
  var->ty = init->ty;

  if (ty->is_flexible && init->kind == INIT_LIST) {
    ty = new_derived_type(NULL, ty->qual, ty);

    Initializer *i = &init->list.data[init->list.cnt - 1];
    if (i->ty->size > 0)
      ty->size += i->ty->size;
    var->ty = ty;
  }
}
