// OpenMP: 文を関数に切り出す（parallel）

#include "omp_int.h"

TLS OmpOutline *omp_outline;

// 外の関数の変数 var を、切り出した関数の中から指す式（受け取ったポインタを通す）。name は外での名前（なければ NULL）
static Node *capture(Obj *var, Token *name, Token *tok) {
  OmpOutline *o = omp_outline;
  for (int i = 0; i < o->n; i++)
    if (o->vars[i] == var)
      return new_unary(ND_DEREF, new_var_node(o->ptrs[i], tok), tok);
  if (o->n == o->cap) {
    o->cap = o->cap ? o->cap * 2 : 16;
    o->vars = realloc(o->vars, sizeof(Obj *) * o->cap);
    o->ptrs = realloc(o->ptrs, sizeof(Obj *) * o->cap);
    o->names = realloc(o->names, sizeof(Token *) * o->cap);
  }
  Obj *p = new_lvar2(pointer_to(var->ty), o->base);
  o->vars[o->n] = var;
  o->ptrs[o->n] = p;
  o->names[o->n] = name;
  o->n++;
  return new_unary(ND_DEREF, new_var_node(p, tok), tok);
}

// 変数への参照（primary から）。切り出した関数の中から外の関数の局所変数を見つけたら、ポインタを通す
Node *omp_ref(Obj *var, Token *tok, bool past_base) {
  if (!omp_outline || !past_base || (var->kind != OBJ_LOCAL && var->kind != OBJ_INDIR))   // OBJ_INDIR は可変長配列
    return new_var_node(var, tok);
  return capture(var, tok, tok);
}

// 可変長配列の長さ（名前のない変数）への参照。外の関数のものなら、ふつうの変数と同じくポインタを通す
Node *omp_vla_len(Obj *len, Token *tok) {
  if (!omp_outline)
    return new_var_node(len, tok);
  for (Obj *v = omp_outline->base->locals; v; v = v->next)      // calc_vla は関数のいちばん外のスコープに作る
    if (v == len)
      return new_var_node(len, tok);
  return capture(len, NULL, tok);
}

// body の字句（{ … } の形。終わりは TK_EOF）を、新しい関数として読んで出力する。呼び出しのコードを返す
Node *omp_outline_region(Token *body, Token *at, char *num_threads, char *if_expr, Token *cont,
                                Token **rest) {
  int id = ++omp_counter;
  char *name = arena_format(&cc1_arena, "__omp_fn%d", id);
  Type *gty = func_type(TY_FUNC, ty_void);
  Obj *g = new_gvar(name, gty);
  g->is_static = true;
  g->is_definition = true;

  // 今のパーサーの状態を控える
  Scope *saved_scope = scope;
  FuncContext *saved_fnctx = fnctx;
  JumpContext *saved_jump = jump_ctx;

  enter_fn_scope(gty);      // 親は今のスコープ（外の関数の型・タグ・列挙の名前も見える）
  Scope *base = scope;
  Obj *ctx = new_param(NULL, pointer_to(pointer_to(ty_void)));
  gty->param_list = ctx;

  OmpOutline o = {.outer = omp_outline, .base = base, .ctx = ctx};
  omp_outline = &o;
  FuncContext gctx = {.fn = g};
  fnctx = &gctx;
  jump_ctx = NULL;

  Token *end;
  g->body = compound_stmt2(&end, skip_tk(body, TK_LCURLY), ND_BLOCK);    // 最後に leave_scope で base を出る
  // ポインタを ctx から受け取る文を、前に置く
  Node head = {0}, *cur = &head;
  for (int i = 0; i < o.n; i++) {
    Node *slot = new_unary(ND_DEREF, new_add(new_var_node(ctx, at), new_num(i, at), at), at);
    Node *asg = new_binary(ND_ASSIGN, new_var_node(o.ptrs[i], at), new_cast(slot, o.ptrs[i]->ty), at);
    cur = cur->next = new_unary(ND_EXPR_STMT, asg, at);
  }
  cur->next = g->body->blk.body;
  g->body->blk.body = head.next;
  add_type(g->body);
  if (gctx.use_vla && !gctx.dont_dealloc_vla && (opt_reuse_stack && !g->dont_reuse_stk))
    g->dealloc_vla = true;
  if (gctx.gotos)
    resolve_gotos(g->body);

  omp_outline = o.outer;
  free(gctx.strlits.buckets);
  fnctx = saved_fnctx;
  scope = saved_scope;
  jump_ctx = saved_jump;
  emit_text(g);

  // 呼び出しのコード: { void *ctx[n]; ctx[i] = &v; …; __monocs_omp_parallel(関数, ctx, スレッドの数, if); }
  push_var_name2(name, strlen(name), at, g);
  OmpStr s = {0};
  int n = o.n ? o.n : 1;
  omp_addf(&s, "{ %s void *__omp_ctx%d[%d];", omp_decls, id, n);
  for (int i = 0; i < o.n; i++) {
    if (o.names[i]) {
      omp_addf(&s, " __omp_ctx%d[%d] = (void *)&%.*s;", id, i, o.names[i]->len, o.names[i]->loc);
      continue;
    }
    // 可変長配列の長さ: 仮の名前を付けて渡す。ここも切り出しの中なら、もう受け取ったポインタをそのまま
    Node *len = omp_vla_len(o.vars[i], at);
    bool own = len->kind == ND_VAR;
    char *tmp = arena_format(&cc1_arena, "__omp_len%d_%d", id, i);
    push_var_name2(tmp, strlen(tmp), at, own ? len->m.var : len->m.lhs->m.var);
    omp_addf(&s, " __omp_ctx%d[%d] = (void *)%s%s;", id, i, own ? "&" : "", tmp);
  }
  omp_addf(&s, " __monocs_omp_parallel(%s, __omp_ctx%d, %s, %s); }", name, id, num_threads ? num_threads : "0",
           if_expr ? if_expr : "1");
  free(o.vars);
  free(o.ptrs);
  free(o.names);
  OmpBuild b;
  ob_init(&b);
  ob_text(&b, s.p);
  free(s.p);
  Token *call = ob_finish(&b, cont);
  return stmt(rest, call, NULL);
}
