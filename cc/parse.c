// 構文解析: ファイル全体（大域の宣言）と始めと終わり

#include "omp_int.h"

void global_declaration(Token **rest, Token *tok, Type *basety, VarAttr *attr) {
  bool first = true;
  for (; comma_list(&tok, &tok, TK_SEMI, !first); first = false) {
    Token *name = NULL;
    Type *ty = declarator2(&tok, tok, basety, &name);

    bool is_fndef = first &&
                    ty->kind == TY_FUNC_INCMP &&
                    (tok->kind == TK_LCURLY || is_typename(tok));

    declarator3(basety, ty, false, is_fndef);
    if (ty->kind != TY_FUNC)
      ty = mode_attr(name, tok, attr, ty);

    if (ty->kind == TY_FUNC) {
      Obj *fn = func_prototype(tok, name, ty, attr, is_fndef);
      func_exportness(fn, attr, is_fndef);

      if (is_fndef) {
        func_definition(rest, tok, fn, ty);
        return;
      }
      assembler_name(&tok, tok, fn);
      continue;
    }

    chk_vardecl(ty, name, tok);
    chk_inline(attr, tok);
    ty = qual_constexpr(ty, attr, tok);

    if (is_vm_ty(ty))
      error_tok(name, "variably-modified type cannot be 'extern' or at file scope");

    bool is_definition = !(attr->strg & SC_EXTERN);
    if (!is_definition) {
      if (tok->kind == TK_EQ) {
        if (scope->parent)
          error_tok(tok, "extern variable cannot be initialized");
        is_definition = true;
      }
    }

    HashEntry *ent = hashmap_tok_entry(&symbols, name);
    Obj *var = ent->val;
    if (var) {
      if (!is_compatible2(var->ty, ty))
        error_tok(name, "incompatible redeclaration");
      if ((!var->is_static && !!(attr->strg & SC_STATIC)) ||
          (var->is_static && !(attr->strg & (SC_STATIC | SC_EXTERN))))
        error_tok(name, "redeclaration has inconsistent 'static'");
      if ((var->kind == OBJ_TLS) != !!(attr->strg & SC_THREAD))
        error_tok(name, "redeclaration with%s thread local",
                  var->kind == OBJ_TLS ? "out" : "");
      if (var->ty->kind == TY_ARRAY && var->ty->size < 0)
        var->ty = ty;
    } else {
      var = ent->val = new_gvar(get_ident(&cc1_arena, name), ty);
      var->is_static = (attr->strg & SC_STATIC) || (attr->strg & SC_CONSTEXPR);
      if (attr->strg & SC_THREAD)
        var->kind = OBJ_TLS;
    }
    push_gvar_name(name, var);

    assembler_name(&tok, tok, var);
    aligned_attr(name, tok, attr, &var->alt_align);
    symbol_attr(name, tok, attr, var);

    if (!is_definition)
      continue;
    if (var->init_data) {
      if (tok->kind == TK_EQ)
        error_tok(tok, "redefinition of '%.*s'", name->len, name->loc);
      continue;
    }
    var->is_definition = true;

    if (attr->strg & SC_CONSTEXPR)
      constexpr_initializer(&tok, skip_tk(tok, TK_EQ), var, var);
    else if (tok->kind == TK_EQ)
      gvar_initializer(&tok, tok->next, var);
  }
  *rest = tok;
}

static Token *free_parsed_tok(Token *tok, Token *end) {
  // OpenMP（omp*.c）は文の字句をつなぎ替えるので、end に届かず別の並びの終わり（EOF）に出ることがある
  while (tok && tok != end && tok->kind != TK_EOF) {
    for (Token *t = tok->attr_next; t;) {
      Token *t2 = t;
      t = t->attr_next;

      while (t2) {
        Token *tmp = t2;
        t2 = t2->next;
        free(tmp);
      }
    }
    Token *tmp = tok;
    tok = tok->next;

    if (!tmp->is_live)
      free(tmp);
  }
  return end;
}

void parse_reset(void) {
  omp_reset();
  free(file_scope.vars.buckets);
  free(file_scope.tags.buckets);
  memset(&file_scope, 0, sizeof(file_scope));
  memset(&globals_head, 0, sizeof(globals_head));
  globals = &globals_head;
  scope = &file_scope;
  free(symbols.buckets);
  symbols = (HashMap){0};
  free(file_strlits.buckets);
  file_strlits = (HashMap){0};
  fnctx = NULL;
  eval_recover = NULL;
  eval_strict = false;
  empty_name = NULL;
  anon_gvar_id = 0;
  static_lvar_id = 0;
  lvar_cnt = 0;
  jump_ctx = NULL;
  free(pack_stk.data);
  pack_stk.data = NULL;
  pack_stk.cnt = pack_stk.capacity = 0;
}

Obj *parse(Token *tok) {
  ty_eval_int = ty_int;

  Obj *glb_head = globals;

  Token *free_head = tok;
  while (tok->kind != TK_EOF) {
    if (free_alloc && !job_pending())     // 作る側が字句（位置）を見る
      free_head = free_parsed_tok(free_head, tok);

    if (consume_tk(&tok, tok, TK_SEMI))
      continue;

    if (tok->kind == TK_asm) {
      TLS static Type ty = {.kind = TY_ASM};
      Obj *obj = new_gvar(NULL, &ty);
      obj->asm_name = str_tok(&tok, skip_tk(tok->next, TK_LPAREN))->str;
      obj->is_definition = true;
      tok = skip_tk(tok, TK_RPAREN);
      continue;
    }

    arena_on(&ast_arena);

    if (tok->kind == TK_PRAGMA) {
      pragma_pack(&tok, tok);
      arena_off(&ast_arena);
      continue;
    }

    if (tok->kind == TK_static_assert) {
      eval_static_assert(&tok, tok->next);
      tok = skip_tk(tok, TK_SEMI);
      arena_off(&ast_arena);
      continue;
    }

    VarAttr attr = {0};
    Type *basety = declspec(&tok, tok, &attr, SC_ALL | SC_INLINE);

    if (tok->kind == TK_SEMI) {
      chk_inline(&attr, tok);
      tok = tok->next;
      arena_off(&ast_arena);
      continue;
    }

    if (attr.strg & SC_TYPEDEF) {
      chk_inline(&attr, tok);
      parse_typedef(&tok, tok, basety, &attr);
      arena_off(&ast_arena);
      continue;
    }

    global_declaration(&tok, tok, basety, &attr);
    job_end_decl();
  }
  job_flush();

  return glb_head->next;
}
