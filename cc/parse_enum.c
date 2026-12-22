// 構文解析: enum と typeof

#include "parse_int.h"

static uint64_t enum_ovf_val(Type *ty) {
  int64_t shft = bit_size(ty) - !ty->is_unsigned;
  return shft < 64 ? ((uint64_t)1 << shft) : 0;
}

static bool chk_enum_fixed_range(bool is_neg, Type *ty, uint64_t val, uint64_t ovf_val) {
  if (is_neg) {
    if (ty->is_unsigned)
      return true;

    // ovf_val == 2^(n-1), valid negative range of val is [-2^(n-1), -1]
    return (int64_t)(ovf_val + val) < 0;
  }
  return val > (ovf_val - 1);
}

static Type *enum_ty_tag(Token *tag, Type *tag_ty) {
  if (tag_ty) {
    if (!tag_ty->is_enum)
      error_tok(tag, "mismatched tag type");
    return tag_ty;
  }

  Type *ty = new_type(TY_ENUM_INCMP, -1, 0);
  ty->is_enum = true;

  if (tag)
    push_tag_scope(tag, ty);
  return ty;
}

Type *enum_specifier(Token **rest, Token *tok) {
  bool is_packed = false;
  bool_attr(tok, TK_ATTR, "packed", &is_packed);
  bool_attr(tok, TK_BATTR, "packed", &is_packed);

  Token *tag = NULL;
  if (tok->kind == TK_IDENT) {
    tag = tok;
    tok = tok->next;
  }

  bool is_fixed = tok->kind == TK_COLON && is_typename(tok->next);

  Type *tag_ty = NULL;
  if (tag) {
    if (tok->kind != TK_LCURLY && !is_fixed) {
      *rest = tok;
      return enum_ty_tag(tag, find_tag(tag));
    }

    if ((tag_ty = find_tag_in_scope(tag)))
      if (tag_ty->is_fixed_enum != is_fixed)
        error_tok(tag, "enum redeclared with%s fixed underlying type",
                  is_fixed ? "" : "out");
  }

  Type *ty = enum_ty_tag(tag, tag_ty);

  if (is_fixed) {
    Type *fixed_ty = unqual(typename(&tok, tok->next));

    if (fixed_ty->is_enum || !is_int_class(fixed_ty))
      error_tok(tok, "invalid enum underlying type");
    if (fixed_ty->kind == TY_BITINT && fixed_ty->bit_cnt > 64)
      error_tok(tok, "large _BitInt unsupported here");

    if (tag_ty) {
      if (fixed_ty->kind != tag_ty->kind ||
          fixed_ty->is_unsigned != tag_ty->is_unsigned ||
          (fixed_ty->kind == TY_BITINT && fixed_ty->bit_cnt != tag_ty->bit_cnt))
        error_tok(tag, "enum redeclared with mismatched fixed underlying type");
    } else {
      *ty = *fixed_ty;
      ty->is_enum = ty->is_fixed_enum = true;
      ty->tag = tag;
    }

    if (tag && tok->kind == TK_SEMI) {
      *rest = tok;
      return ty;
    }
  }

  tok = skip_tk(tok, TK_LCURLY);

  bool is_redecl = false;
  if (tag_ty && tag_ty->kind != TY_ENUM_INCMP) {
    if (opt_std < STD_C23)
      error_tok(tag, "redefinition of '%.*s'", tag->len, tag->loc);
    else if (tag_ty->enums)
      is_redecl = true;
  }

  int64_t min_val = 0;
  uint64_t max_val = 0;
  HashMap redecl_map = {0};
  EnumVal head = {0};
  EnumVal *cur = &head;

  Type *dyn_ty;
  uint64_t ovf_val;
  if (ty->is_fixed_enum) {
    dyn_ty = NULL;
    ovf_val = enum_ovf_val(ty);
  } else {
    // assume 32-bit int
    dyn_ty = ty_int;
    ovf_val = (uint64_t)INT32_MAX + 1;
  }

  uint64_t val = 0;
  bool is_neg = false;
  bool first = true;
  for (; braced_list(&tok, &tok, !first); first = false, val++) {
    Token *name = ident_tok(&tok, tok);

    if (consume_tk(&tok, tok, TK_EQ)) {
      Type *val_ty;
      val = const_expr2(&tok, tok, &val_ty);

      is_neg = (!val_ty->is_unsigned && (int64_t)val < 0);

      if (dyn_ty) {
        // assume 32-bit int
        if (is_neg ? (int64_t)val >= INT32_MIN : val <= INT32_MAX) {
          dyn_ty = ty_int;
          ovf_val = (uint64_t)INT32_MAX + 1;
        } else {
          dyn_ty = unqual(val_ty);
          ovf_val = enum_ovf_val(dyn_ty);
        }
      } else {
        if (chk_enum_fixed_range(is_neg, ty, val, ovf_val))
          error_tok(name, "enum value out of underlying type range");
      }
    } else {
      if (val == 0)
        is_neg = false;

      if (val == ovf_val) {
        if (dyn_ty) {
          // assume 32-bit int
          if (!dyn_ty->is_unsigned && (ovf_val - 1 < INT64_MAX))
            dyn_ty = enum_ty[ETY_I64], ovf_val = (uint64_t)INT64_MAX + 1;
          else if (dyn_ty->is_unsigned && (ovf_val - 1 < UINT64_MAX))
            dyn_ty = enum_ty[ETY_U64], ovf_val = (uint64_t)UINT64_MAX + 1;
          else
            error_tok(name, "enum value overflowed");
        } else {
          if (!first)
            error_tok(name, "enum value overflowed");
        }
      }
    }

    HashEntry *ent = hashmap_get_or_insert(&decl_scope()->vars, name->loc, name->len);
    VarScope *vsc = ent->val;
    if (vsc) {
      if (is_redecl && vsc->enum_val && vsc->enum_val->ty == ty && vsc->enum_val->val == val) {
        HashEntry *re_ent = hashmap_get_or_insert(&redecl_map, name->loc, name->len);
        if (!re_ent->val) {
          re_ent->val = (void *)1;
          continue;
        }
      }
      error_tok(name, "redefinition of '%.*s'", name->len, name->loc);
    } else {
      cur = cur->next = arena_malloc(&cc1_arena, sizeof(EnumVal));
      cur->val = val;
      cur->ty = dyn_ty ? dyn_ty : ty;
      cur->name = name;
      name->is_live = true;

      vsc = ent->val = arena_calloc(fnctx ? &ast_arena : &cc1_arena, sizeof(VarScope));
      vsc->enum_val = cur;

      if (is_neg)
        min_val = MIN(min_val, (int64_t)val);
      else
        max_val = MAX(max_val, val);
    }
  }
  cur->next = NULL;

  bool_attr(tok, TK_ATTR, "packed", &is_packed);
  *rest = tok;

  if (is_redecl) {
    free(redecl_map.buckets);

    int64_t cnt = 0;
    for (EnumVal *ev = ty->enums; ev; ev = ev->next)
      cnt++;
    if (cnt != redecl_map.used || head.next)
      error_tok(tag, "enum redeclaration mismatch");
    return ty;
  }

  if (!(ty->enums = head.next))
    error_tok(tok, "empty enum specifier");

  if (ty->is_fixed_enum)
    return ty;

  for (EnumVal *ev = ty->enums; ev; ev = ev->next)
    ev->ty = ty;

  EnumType ety = ETY_I8;
  if (min_val < INT8_MIN) {
    if (min_val >= INT16_MIN)
      ety = MAX(ety, ETY_I16);
    else if (min_val >= INT32_MIN)
      ety = MAX(ety, ETY_I32);
    else
      ety = MAX(ety, ETY_I64);
  }

  if (max_val > INT8_MAX) {
    if (max_val <= UINT8_MAX)
      ety = MAX(ety, ETY_U8);
    else if (max_val <= INT16_MAX)
      ety = MAX(ety, ETY_I16);
    else if (max_val <= UINT16_MAX)
      ety = MAX(ety, ETY_U16);
    else if (max_val <= INT32_MAX)
      ety = MAX(ety, ETY_I32);
    else if (max_val <= UINT32_MAX)
      ety = MAX(ety, ETY_U32);
    else if (max_val <= INT64_MAX)
      ety = MAX(ety, ETY_I64);
    else
      ety = ETY_U64;
  }

  if (!(is_packed || opt_short_enums))
    ety = MAX(ety, ety_of_int);

  bool is_int = ety <= ety_of_int;
  if ((min_val && (ety & 1)) || (!min_val && !(ety & 1))) {
    ety++;
    if (ety > ETY_U64)
      error_tok(tok, "unsupported enum value range");
  }

  Type *base_ty = enum_ty[ety];

  for (Type *t = ty; t; t = t->decl_next) {
    t->kind = base_ty->kind;
    t->is_unsigned = base_ty->is_unsigned;
    t->size = base_ty->size;
    t->align = MAX(t->align, base_ty->align);
    t->is_int_enum = is_int;
  }
  return ty;
}

Type *typeof_specifier(Token **rest, Token *tok, VarAttr *attr) {
  tok = skip_tk(tok, TK_LPAREN);

  Type *ty;
  if (is_typename(tok)) {
    ty = declspec(&tok, tok, attr, SC_ALL | SC_INLINE);
    ty = declarator(&tok, tok, ty, NULL);
  } else {
    Node *node = expression(&tok, tok);
    add_type(node);
    ty = node->ty;

    if (is_vm_ty(ty))
      attr->typeof_vm_expr = node;
  }
  *rest = skip_tk(tok, TK_RPAREN);
  return ty;
}
