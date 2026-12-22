// 構文解析: 初期化子から、定数のデータと代入を作る

#include "parse_int.h"

// For local variable initializer.
typedef struct InitDesg InitDesg;
struct InitDesg {
  InitDesg *parent;
  int idx;
  Member *member;
  Obj *var;
};

static void write_gvar_data(Relocation **cur, Initializer *init, char *buf, int offset, EvalKind ev_kind);
static void constexpr_initializer2(Initializer *init, Obj *init_var, Obj *var);

static Node *init_desg_expr(InitDesg *desg, Token *tok) {
  if (desg->var)
    return new_var_node(desg->var, tok);

  if (desg->member) {
    Node *node = new_unary(ND_MEMBER, init_desg_expr(desg->parent, tok), tok);
    node->m.member = desg->member;
    return node;
  }

  Node *lhs = init_desg_expr(desg->parent, tok);
  Node *rhs = new_num(desg->idx, tok);
  return new_unary(ND_DEREF, new_add(lhs, rhs, tok), tok);
}

static Node *init_num_tok(Initializer *init, Node *node) {
  if (init->kind == INIT_TOK) {
    convert_pp_number(init->tok, node);
    return node;
  }
  add_type(init->expr);
  return init->expr;
}

static void create_lvar_init(Node **cur, Initializer *init, InitDesg *desg, Token *tok) {
  switch (init->kind) {
  case INIT_NONE:
  case INIT_FLEX:
  case INIT_FLEX_NESTED: {
    return;
  }
  case INIT_TOK:
  case INIT_EXPR: {
    Node *node = init_num_tok(init, new_node(ND_NUM, init->tok));

    Node *n = new_binary(ND_ASSIGN, init_desg_expr(desg, tok), node, tok);
    add_type(n);
    (*cur) = (*cur)->next = n;
    return;
  }
  case INIT_STR_ARRAY: {
    Token *str = init->tok;
    Obj *var = new_anon_gvar(init->ty);
    var->is_string_lit = true;
    var->init_data = malloc(init->ty->size);

    if (init->ty->size <= str->ty->size) {
      memcpy(var->init_data, str->str, init->ty->size);
    } else {
      memcpy(var->init_data, str->str, str->ty->size);
      memset(var->init_data + str->ty->size, 0, init->ty->size - str->ty->size);
    }

    Node *n = new_binary(ND_ASSIGN, init_desg_expr(desg, tok), new_var_node(var, tok), tok);
    add_type(n->m.lhs);
    add_type(n->m.rhs);
    n->ty = ty_void;

    // non-static struct with flexible array member, supported as extension
    if (n->m.lhs->ty->size < 0)
      n->m.lhs->ty = init->ty;

    (*cur) = (*cur)->next = n;
    return;
  }
  case INIT_NUM_SEQ: {
    Obj *var = new_anon_gvar(init->ty);
    int64_t fill_sz = init->numseq.len * init->ty->base->size;
    var->is_string_lit = true;
    var->init_data = malloc(init->ty->size);

    write_gvar_data(NULL, init, var->init_data, 0, EV_CONST);

    if (init->ty->size > fill_sz)
      memset(var->init_data + fill_sz, 0, init->ty->size - fill_sz);

    Node *n = new_binary(ND_ASSIGN, init_desg_expr(desg, tok), new_var_node(var, tok), tok);
    add_type(n->m.lhs);
    add_type(n->m.rhs);
    n->ty = ty_void;
    (*cur) = (*cur)->next = n;
    return;
  }
  case INIT_LIST: {
    if (init->ty->kind == TY_ARRAY) {
      for (int i = 0; i < init->list.cnt; i++) {
        InitDesg desg2 = {.parent = desg, .idx = i};
        create_lvar_init(cur, &init->list.data[i], &desg2, tok);
      }
      return;
    }
    if (init->ty->kind == TY_STRUCT || init->ty->kind == TY_UNION) {
      for (Member *mem = init->ty->members; mem_iter(&mem); mem = mem->next) {
        if (init->ty->kind == TY_UNION && init->list.union_idx != mem->idx)
          continue;

        InitDesg desg2 = {.parent = desg, .member = mem};
        create_lvar_init(cur, &init->list.data[mem->idx], &desg2, tok);
      }
      return;
    }
    break;
  }
  case INIT_COPY: {
    Node *n;
    if (!init->cpy.init->has_copy) {
      init->cpy.init->has_copy = true;
      create_lvar_init(cur, init->cpy.init, desg, tok);

      n = new_binary(ND_ASSIGN, new_var_node(init->cpy.var, tok),
                     init_desg_expr(desg, tok), tok);
    } else {
      n = new_binary(ND_ASSIGN, init_desg_expr(desg, tok),
                     new_var_node(init->cpy.var, tok), tok);
    }
    add_type(n);
    (*cur) = (*cur)->next = n;
    return;
  }
  }
  internal_error();
}

static bool promote_int_constexpr(Initializer *init, Type *ty) {
  if (opt_std <= STD_C23 ||
      !(ty->qual & Q_CONST) ||
      (ty->qual & Q_VOLATILE) ||
      !is_int_class(ty))
    return false;

  switch (init->kind) {
  case INIT_NONE: // C23 "={}"
    return true;
  case INIT_TOK:
    if (init->tok->kind == TK_PP_NUM)
      return is_pp_token_int(init->tok);
    if (init->tok->kind == TK_CHAR_LIT)
      return true;
    break;
  case INIT_EXPR: {
    Node *exp = init->expr;
    add_type(exp);

    if (is_integer(exp->ty))
      return is_const_expr_strict(exp, NULL);
    if (exp->ty->kind == TY_BITINT)
      return is_const_bitint_strict(exp, NULL);
  }
  }
  return false;
}

Node *lvar_initializer(Token **rest, Token *tok, Obj *var, bool try_promote) {
  Initializer init = {0};
  initializer(rest, tok, &init, var);

  if (try_promote && promote_int_constexpr(&init, var->ty)) {
    Obj *init_var = new_static_lvar(var->ty);

    constexpr_initializer2(&init, init_var, var);

    free_initializers(&init);
    return constexpr_lvar_init(init_var, var, tok);
  }

  Node head = {0};
  InitDesg desg = {.var = var};

  create_lvar_init(&(Node *){&head}, &init, &desg, tok);

  free_initializers(&init);

  if (opt_optimize && (init.kind == INIT_EXPR || init.kind == INIT_TOK))
    return head.next;

  Node *node = new_node(ND_INIT_SEQ, tok);
  node->m.var = var;
  node->m.lhs = head.next;
  node->ty = ty_void;
  return node;
}

uint64_t read_buf(char *buf, int sz) {
  if (sz == 1)
    return BUFF_CAST(uint8_t, buf);
  if (sz == 2)
    return BUFF_CAST(uint16_t, buf);
  if (sz == 4)
    return BUFF_CAST(uint32_t, buf);
  if (sz == 8)
    return BUFF_CAST(uint64_t, buf);
  internal_error();
}

long_double_t read_double_buf(char *buf, Type *ty) {
  if (ty->kind == TY_FLOAT)
    return BUFF_CAST(float, buf);
  if (ty->kind == TY_DOUBLE)
    return BUFF_CAST(double, buf);
  if (ty->kind == TY_LDOUBLE)
    return BUFF_CAST(long_double_t, buf);
  internal_error();
}

static void write_gvar_data(Relocation **cur, Initializer *init, char *buf, int offset,
                            EvalKind ev_kind);

static void add_rel(Relocation **cur, int offset, const Relocation *src) {
  Relocation *rel = arena_calloc(fnctx ? &ast_arena : &cc1_arena, sizeof(Relocation));
  *rel = *src;
  rel->next = NULL;
  rel->offset = offset;
  (*cur) = (*cur)->next = rel;
}

// const の変数・複合リテラルの中身をそのまま写せるなら、写して true
static bool copy_const_var(Relocation **cur, Initializer *init, char *buf, int offset) {
  int sofs;
  Obj *var = NULL;
  if (is_compatible(init->ty, init->expr->ty))
    var = eval_var(init->expr, &sofs, false);
  if (!var || !(var->is_compound_lit || is_static_const_var(var)))
    return false;

  Relocation *srel = var->rel;
  while (srel && srel->offset < sofs)
    srel = srel->next;

  int end = MIN(init->ty->size, var->ty->size - sofs);
  char *data = var->init_data ? var->init_data : var->constexpr_data;
  for (int pos = 0; pos < end;) {
    if (srel && srel->offset == pos + sofs) {
      add_rel(cur, pos + offset, srel);
      srel = srel->next;
      pos += 8;
    } else {
      buf[pos + offset] = data[pos + sofs];
      pos++;
    }
  }
  return true;
}

// 1 つの式（か数の字句）
static void write_gvar_expr(Relocation **cur, Initializer *init, char *buf, int offset,
                            EvalKind ev_kind) {
  Type *ty = init->ty;
  Node *node = init_num_tok(init, &(Node){.kind = ND_NUM, .tok = init->tok});
  node = assign_cast(ty, node);

  if (ty->kind == TY_ARRAY)
    error_tok(node->tok, "array initializer must be an initializer list");

  // Direct initialization with a const variable
  if (init->kind == INIT_EXPR && copy_const_var(cur, init, buf, offset))
    return;

  if (ty->is_complex) {
    cx_write_const(node, buf + offset, ty);
    return;
  }

  if (is_integer(ty) || ty->kind == TY_PTR || ty->kind == TY_NULLPTR) {
    EvalContext ctx = {.kind = (ty->size != ty_nullptr->size) ? EV_CONST : ev_kind};
    int64_t val = eval2(node, &ctx);
    if (ctx.label || ctx.var)
      add_rel(cur, offset, &(Relocation){.label = ctx.label, .var = ctx.var, .addend = val});
    else
      memcpy(buf + offset, &val, ty->size);
    return;
  }

  if (is_flonum(ty)) {
    FPVal fval = {0};
    eval_fp(node, &fval);
    memcpy(buf + offset, &fval, ty->size);
    return;
  }

  if (ty->kind == TY_BITINT) {
    BitBuf *val = eval_bitint(node);
    clean_bitint(val, node->ty);
    memcpy(buf + offset, val, ty->size);
    free(val);
    return;
  }

  error_tok(node->tok, "invalid initializer");
}

// ビットフィールド mem に val を書く（loc は mem の始まりのバイト）
static void write_bitfield(char *loc, Member *mem, uint64_t val) {
  if (mem->is_aligned_bitfield) {
    int sz = next_pow_of_two(mem->bit_offset + mem->bit_width) / 8;
    uint64_t oldval = read_buf(loc, sz);
    uint64_t mask = ((uint64_t)1 << mem->bit_width) - 1;
    uint64_t combined = oldval | ((val & mask) << mem->bit_offset);
    memcpy(loc, &combined, sz);
    return;
  }
  int rem = mem->bit_offset + mem->bit_width;
  if (mem->bit_offset) {
    int shft = 8 - mem->bit_offset;
    *loc = ((uint8_t)(*loc << shft) >> shft) | (val << mem->bit_offset);
    val >>= shft;
    rem -= 8;
    loc++;
  }
  for (; rem >= 8; rem -= 8, loc++, val >>= 8)
    *loc = val;
  if (rem > 0) {
    val &= (1 << rem) - 1;
    *loc = (*loc >> rem) << rem | val;
  }
}

static void write_gvar_bitfield(Initializer *init, Member *mem, char *loc) {
  Node *node = init_num_tok(init, &(Node){.kind = ND_NUM, .tok = init->tok});
  node = assign_cast(mem->ty, node);

  if (mem->ty->kind == TY_BITINT) {
    BitBuf *val = eval_bitint(node);
    eval_bitint_bitfield_save(mem->ty->bit_cnt, val, (void *)loc, mem->bit_width,
                              mem->bit_offset);
    free(val);
    return;
  }
  write_bitfield(loc, mem, eval(node));
}

// 構造体・共用体の { … }
static void write_gvar_members(Relocation **cur, Initializer *init, char *buf, int offset,
                               EvalKind ev_kind) {
  for (Member *mem = init->ty->members; mem_iter(&mem); mem = mem->next) {
    if (init->ty->kind == TY_UNION && init->list.union_idx != mem->idx)
      continue;

    Initializer *init2 = &init->list.data[mem->idx];
    if (mem->is_bitfield && (init2->kind == INIT_EXPR || init2->kind == INIT_TOK))
      write_gvar_bitfield(init2, mem, buf + offset + mem->offset);
    else
      write_gvar_data(cur, init2, buf, offset + mem->offset, ev_kind);
  }
}

static void write_gvar_data(Relocation **cur, Initializer *init, char *buf, int offset,
                            EvalKind ev_kind) {
  switch (init->kind) {
  case INIT_NONE:
  case INIT_FLEX:
  case INIT_FLEX_NESTED:
    return;
  case INIT_TOK:
  case INIT_EXPR:
    write_gvar_expr(cur, init, buf, offset, ev_kind);
    return;
  case INIT_STR_ARRAY: {
    size_t len = MIN(init->ty->array_len, init->tok->ty->array_len);
    memcpy(buf + offset, init->tok->str, init->ty->base->size * len);
    return;
  }
  case INIT_NUM_SEQ: {
    Initializer tmp = {.kind = INIT_TOK, .ty = init->ty->base};
    int sz = init->ty->base->size;
    int64_t cnt = 0;
    for (Token *t = init->numseq.start; braced_list(&t, &t, cnt); t = t->next) {
      if (cnt >= init->ty->array_len)
        break;
      tmp.tok = t;
      write_gvar_data(cur, &tmp, buf, offset + sz * cnt, ev_kind);
      cnt++;
    }
    return;
  }
  case INIT_LIST:
    if (init->ty->kind == TY_ARRAY) {
      int sz = init->ty->base->size;
      for (int i = 0; i < init->list.cnt; i++)
        write_gvar_data(cur, &init->list.data[i], buf, offset + sz * i, ev_kind);
      return;
    }
    if (init->ty->kind == TY_STRUCT || init->ty->kind == TY_UNION) {
      write_gvar_members(cur, init, buf, offset, ev_kind);
      return;
    }
  }
  internal_error();
}

void gvar_initializer(Token **rest, Token *tok, Obj *var) {
  bool ctx = false;
  if (fnctx) {
    ctx = fnctx->is_static_init_context;
    fnctx->is_static_init_context = true;
  }
  Initializer init = {0};
  initializer(rest, tok, &init, var);

  Relocation head = {0};
  char *buf = calloc(1, var->ty->size);

  write_gvar_data(&(Relocation *){&head}, &init, buf, 0, EV_LABEL);

  var->rel = head.next;
  var->init_data = buf;

  free_initializers(&init);

  if (fnctx)
    fnctx->is_static_init_context = ctx;
}

void constexpr_initializer(Token **rest, Token *tok, Obj *init_var, Obj *var) {
  bool ctx = false;
  if (fnctx) {
    ctx = fnctx->is_static_init_context;
    fnctx->is_static_init_context = true;
  }
  Initializer init = {0};
  initializer(rest, tok, &init, init_var);

  constexpr_initializer2(&init, init_var, var);

  free_initializers(&init);

  if (fnctx)
    fnctx->is_static_init_context = ctx;
}

static void constexpr_initializer2(Initializer *init, Obj *init_var, Obj *var) {
  Relocation head = {0};
  char *buf = calloc(1, init_var->ty->size);

  write_gvar_data(&(Relocation *){&head}, init, buf, 0, EV_CONST);

  init_var->init_data = var->constexpr_data = buf;
  init_var->rel = head.next;
  var->ty = init_var->ty;
}
