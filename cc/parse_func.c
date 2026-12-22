// 構文解析: 関数の定義と宣言、typedef

#include "parse_int.h"

Node *parse_typedef(Token **rest, Token *tok, Type *basety, VarAttr *attr) {
  Node *node = NULL;
  bool first = true;
  for (; comma_list(rest, &tok, TK_SEMI, !first); first = false) {
    Token *name = NULL;
    Type *ty = declarator(&tok, tok, basety, &name);

    if (!name)
      error_tok(tok, "typedef name omitted");
    ty = mode_attr(name, tok, attr, ty);
    if (!scope->parent && is_vm_ty(ty))
      error_tok(tok, "variably-modified type at file scope");

    int align = 0;
    aligned_attr(name, tok, attr, &align);

    HashEntry *ent = hashmap_get_or_insert(&decl_scope()->vars, name->loc, name->len);
    VarScope *vsc = ent->val;
    if (vsc) {
      if (!vsc->type_def)
        error_tok(name, "redeclaration of '%.*s'", name->len, name->loc);
      if (!is_compatible2(ty, vsc->type_def))
        error_tok(name, "incompatible redeclaration");
      if (is_vm_ty(ty) || is_vm_ty(vsc->type_def))
        error_tok(name, "redefining typedef of variably-modified type");
      if (align > vsc->type_def->align)
        vsc->type_def = aligned_type(align, vsc->type_def);
    } else {
      vsc = ent->val = arena_calloc(fnctx ? &ast_arena : &cc1_arena, sizeof(VarScope));
      if (align)
        vsc->type_def = aligned_type(align, ty);
      else
        vsc->type_def = ty;
      chain_expr(&node, calc_vla(ty, tok));
    }
  }
  return node;
}

static void chk_param_ty(Type *fn, Type *ty, int idx, Token *tok) {
  int i = 0;
  for (Obj *p = fn->param_list; p; p = p->param_next, i++) {
    if (i == idx) {
      if (!is_compatible(p->ty, ty))
        error_tok(tok, "mismatched parameter type");
      return;
    }
  }
  internal_error();
}

static Node *func_old_style_param(Token **rest, Token *tok, Type *prot_ty, Type *def_ty) {
  if (!prot_ty->is_oldstyle) {
    def_ty->is_oldstyle = false;

    Obj *p1 = prot_ty->param_list;
    Obj *p2 = def_ty->param_list;
    while (p1 && p2) {
      p1 = p1->param_next;
      p2 = p2->param_next;
    }
    if (!p1 != !p2)
      error_tok(tok, "parameter count mismatch");
  }

  Node *expr = NULL;
  while (is_typename(tok)) {
    VarAttr attr = {0};
    Type *basety = declspec(&tok, tok, &attr, SC_REGISTER);

    chain_expr(&expr, calc_vla2(basety, tok, &attr));

    do {
      Token *name = NULL;
      Type *raw_ty = declarator2(&tok, tok, basety, &name);
      Type *ty = param_declarator(basety, raw_ty, tok, true);

      chain_expr(&expr, calc_vla(raw_ty, tok));

      if (!name)
        error_tok(tok, "expected identifier");

      int idx = 0;
      Obj *var = def_ty->param_list;
      for (; var; var = var->param_next, idx++)
        if (equal(name, var->name))
          break;

      if (!var)
        error_tok(name, "no such parameter");

      if (!prot_ty->is_oldstyle) {
        chk_param_ty(prot_ty, ty, idx, name);

        var->ty = ty;
        push_var_name(name, var);
        continue;
      }

      Type *promoted = NULL;
      if (is_integer(ty) && ty->size < ty_int->size)
        promoted = ty_int;
      else if (ty->kind == TY_FLOAT)
        promoted = ty_double;

      if (!promoted) {
        var->ty = ty;
        push_var_name(name, var);
      } else {
        var->ty = promoted;
        Node *lhs = new_var_node(new_lvar2(ty, decl_scope()), name);
        push_var_name(name, lhs->m.var);

        Node *rhs = new_var_node(var, name);
        if (ty->kind == TY_BOOL)
          rhs = new_binary(ND_BITAND, rhs, new_num(1, name), name);
        chain_expr(&expr, new_binary(ND_ASSIGN, lhs, rhs, name));
      }
    } while (comma_list(&tok, &tok, TK_SEMI, true));
  }

  int idx = 0;
  Obj *var = def_ty->param_list;
  for (; var; var = var->param_next, idx++) {
    if (var->ty)
      continue;

    if (!prot_ty->is_oldstyle)
      chk_param_ty(prot_ty, ty_int, idx, tok);

    var->ty = ty_int;
    push_var_name2(var->name, strlen(var->name), tok, var);
  }

  *rest = tok;
  return expr;
}

void func_definition(Token **rest, Token *tok, Obj *fn, Type *ty) {
  if (scope->parent)
    error_tok(tok, "nested function not supported");
  if (ty->return_ty->size < 0)
    error_tok(tok, "incomplete return type");
  fn->is_definition = true;

  Type *prot_ty = fn->ty;
  fn->ty = ty;

  fnctx = &(FuncContext){.fn = fn};

  Node *precalc = NULL;

  if (!ty->scopes) {
    enter_fn_scope(ty);
  } else {
    scope = ty->scopes;

    if (ty->is_oldstyle)
      precalc = func_old_style_param(&tok, tok, prot_ty, ty);
    else
      precalc = ty->pre_calc;
  }

  fn->body = compound_stmt2(rest, skip_tk(tok, TK_LCURLY), ND_BLOCK);

  if (precalc) {
    precalc = new_unary(ND_EXPR_STMT, precalc, tok);
    precalc->next = fn->body->blk.body;
    fn->body->blk.body = precalc;
  }
  add_type(fn->body);

  if (fnctx->use_vla &&
      !fnctx->dont_dealloc_vla &&
      (opt_reuse_stack && !fnctx->fn->dont_reuse_stk))
    fn->dealloc_vla = true;

  if (fnctx->gotos)
    resolve_gotos(fn->body);

  emit_text(fn);

  free(fnctx->strlits.buckets);
  fnctx = NULL;
}

static void set_returns_twice(Obj *fn) {
  if (strstr(fn->name, "setjmp") ||
      strstr(fn->name, "savectx") ||
      strstr(fn->name, "vfork") ||
      strstr(fn->name, "getcontext"))
    fn->returns_twice = true;
}

Obj *func_prototype_implicit(Token *name) {
  HashEntry *ent = hashmap_get_or_insert(&symbols, name->loc, name->len);
  Obj *fn = ent->val;
  if (!fn) {
    Type *ty = func_type(TY_FUNC, ty_int);
    ty->is_oldstyle = true;

    fn = ent->val = new_gvar(get_ident(&cc1_arena, name), ty);
    set_returns_twice(fn);
  }
  push_gvar_name(name, fn);
  return fn;
}

static void clear_fn_obj_state(Obj *fn) {
  fn->dont_reuse_stk = false;
  fn->dealloc_vla = false;
}

Obj *func_prototype(Token *tok, Token *name, Type *ty, VarAttr *attr, bool is_def) {
  if (!name)
    error_tok(tok, "function name omitted");
  if (is_vm_ty(ty->return_ty))
    error_tok(name, "cannot return variably-modified type");
  if (attr->strg & (SC_AUTO | SC_CONSTEXPR | SC_REGISTER | SC_THREAD))
    error_tok(name, "invalid storage class for function");

  bool is_gnu_inline = false;
  if (attr->strg & SC_INLINE) {
    is_gnu_inline = attr->is_gnu_inline || opt_gnu89_inline || opt_std < STD_C99;
    DeclAttr(bool_attr, "gnu_inline", &is_gnu_inline);
  }

  HashEntry *ent = hashmap_get_or_insert(&symbols, name->loc, name->len);
  Obj *fn = ent->val;
  if (fn) {
    if (!is_compatible(fn->ty, ty))
      error_tok(name, "incompatible redeclaration");
    if (fn->ty->is_oldstyle && !ty->is_oldstyle)
      fn->ty = ty;

    if (fn->is_gnu_inline && !fn->export_fn && !fn->is_static) {
      if (attr->strg & SC_STATIC) {
        fn->is_static = true;
        fn->is_definition = false;

        clear_fn_obj_state(fn);
      } else if (is_def && fn->is_definition) {
        if (is_gnu_inline && (attr->strg & SC_EXTERN))
          error_tok(name, "redefinition of %s", fn->name);

        clear_fn_obj_state(fn);
      }
    } else {
      if (attr->strg & SC_STATIC && !fn->is_static)
        error_tok(name, "static declaration follows a non-static declaration");
      if (is_def && fn->is_definition)
        error_tok(name, "redefinition of %s", fn->name);

      if (!fn->is_definition && !fn->is_gnu_inline)
        if (is_gnu_inline && (attr->strg & SC_EXTERN))
          fn->export_fn = false;
    }
  } else {
    fn = ent->val = new_gvar(get_ident(&cc1_arena, name), ty);
    fn->is_static = attr->strg & SC_STATIC;
    set_returns_twice(fn);
  }
  push_gvar_name(name, fn);

  fn->is_gnu_inline |= is_gnu_inline;

  aligned_attr(name, tok, attr, &fn->alt_align);
  symbol_attr(name, tok, attr, fn);
  func_attr(name, tok, attr, fn);
  return fn;
}

void func_exportness(Obj *fn, VarAttr *attr, bool is_def) {
  if (!fn->is_static && !fn->export_fn && !scope->parent) {
    if (fn->is_gnu_inline) {
      if (is_def)
        fn->export_fn = !(attr->strg & SC_INLINE) || !(attr->strg & SC_EXTERN);
      else
        fn->export_fn = (attr->strg & SC_INLINE) && !(attr->strg & SC_EXTERN);
    } else {
      fn->export_fn = !(attr->strg & SC_INLINE) || (attr->strg & SC_EXTERN);
    }
  }
}
