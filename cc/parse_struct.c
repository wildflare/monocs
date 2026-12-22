// 構文解析: struct・union とメンバーの参照

#include "parse_int.h"

static Type *struct_decl(Type *ty, int align, int pack_align);
static Type *union_decl(Type *ty, int align, int pack_align);

static void chk_mem_name2(HashMap *map, Token *name) {
  HashEntry *ent = hashmap_get_or_insert(map, name->loc, name->len);
  Token *prv = ent->val;
  if (prv) {
    notice_tok(name, "duplicated member name");
    error_tok(prv, "previously declared here");
  }
  ent->val = name;
}

static void chk_mem_name(HashMap *map, Member *members) {
  for (Member *mem = members; mem; mem = mem->next) {
    if (mem->name)
      chk_mem_name2(map, mem->name);
    else if (mem->ty->kind == TY_STRUCT || mem->ty->kind == TY_UNION)
      chk_mem_name(map, mem->ty->members);
  }
}

static bool chk_bitfield_width(int64_t width, Member *mem) {
  if (width < 0)
    return true;
  if (width == 0)
    return mem->name;
  return width > bit_size(mem->ty);
}

static void struct_members(Token **rest, Token *tok, Type *ty) {
  Member head = {0};
  Member *cur = &head;
  Token *flex_tok = NULL;
  HashMap names = {0};
  bool has_const = false;

  while (tok->kind != TK_RCURLY) {
    if (consume_tk(&tok, tok, TK_SEMI))
      continue;
    if (tok->kind == TK_PRAGMA) {
      pragma_pack(&tok, tok);
      continue;
    }
    if (tok->kind == TK_static_assert) {
      eval_static_assert(&tok, tok->next);
      tok = skip_tk(tok, TK_SEMI);
      continue;
    }

    VarAttr attr = {0};
    Type *basety = declspec(&tok, tok, &attr, SC_NONE);

    // Anonymous struct member
    if (tok->kind == TK_SEMI && (basety->kind == TY_STRUCT || basety->kind == TY_UNION)) {
      if (basety->size < 0)
        error_tok(tok, "member has incomplete type");
      if (basety->tag && !opt_ms_anon_struct)
        error_tok(tok,
                  "enable MSVC anonymous struct extension with `-fms-anonymous-structs`");
      chk_mem_name(&names, basety->members);

      Member *mem = calloc(1, sizeof(Member));
      mem->ty = basety;

      tok = tok->next;
      cur = cur->next = mem;
      has_const |= (mem->ty->qual & Q_CONST) | mem->ty->has_const_member;
      continue;
    }

    // Regular struct members
    bool first = true;
    for (; comma_list(&tok, &tok, TK_SEMI, !first); first = false) {
      Member *mem = calloc(1, sizeof(Member));
      mem->ty = declarator(&tok, tok, basety, &mem->name);
      if (mem->name) {
        chk_mem_name2(&names, mem->name);
        mem->name->is_live = true;
      }
      if (is_vm_ty(mem->ty) || mem->ty->kind == TY_FUNC || mem->ty->kind == TY_VOID)
        error_tok(tok, "invalid member type");

      if (consume_tk(&tok, tok, TK_COLON)) {
        if (!is_int_class(mem->ty))
          error_tok(tok, "bit-field not integer");

        int64_t width = const_expr(&tok, tok);
        if (chk_bitfield_width(width, mem))
          error_tok(tok, "invalid bit-field width");

        mem->bit_width = width;
        mem->is_bitfield = true;
      } else if (!mem->name) {
        error_tok(tok, "expected member name");
      }

      aligned_attr(mem->name, tok, &attr, &mem->alt_align);
      mem_attr(mem->name, tok, &attr, mem);
      cur = cur->next = mem;

      Type *elemty = get_elem(mem->ty);
      has_const |= (elemty->qual & Q_CONST) | elemty->has_const_member;

      if (mem->ty->size < 0) {
        if (mem->ty->kind == TY_ARRAY && ty->kind == TY_STRUCT && !flex_tok) {
          flex_tok = tok;
          continue;
        }
        error_tok(flex_tok ? flex_tok : tok, "member has incomplete type");
      }
    }
  }
  free(names.buckets);
  *rest = tok->next;

  if (flex_tok) {
    if (cur->ty->size >= 0)
      error_tok(flex_tok, "member has incomplete type");
    ty->is_flexible = true;
  }
  ty->members = head.next;
  ty->has_const_member = has_const;
}

static Type *struct_ty_tag(TypeKind kind, Token *tag, Type *tag_ty) {
  if (tag_ty) {
    if (tag_ty->kind != kind)
      error_tok(tag, "mismatched tag type");
    return tag_ty;
  }

  Type *ty = new_type(kind, -1, 0);

  if (tag)
    push_tag_scope(tag, ty);
  return ty;
}

Type *struct_union_decl(Token **rest, Token *tok, TypeKind kind) {
  bool is_packed = false;
  bool_attr(tok, TK_ATTR, "packed", &is_packed);
  bool_attr(tok, TK_BATTR, "packed", &is_packed);

  int alt_align = 0;
  attr_aligned(tok, TK_ATTR, &alt_align);
  attr_aligned(tok, TK_BATTR, &alt_align);

  Token *tag = NULL;
  if (tok->kind == TK_IDENT) {
    tag = tok;
    tok = tok->next;
  }

  Type *tag_ty = NULL;
  if (tag) {
    if (tok->kind != TK_LCURLY) {
      if (tok->kind == TK_SEMI)
        tag_ty = find_tag_in_scope(tag);
      else
        tag_ty = find_tag(tag);

      *rest = tok;
      return struct_ty_tag(kind, tag, tag_ty);
    }
    tag_ty = find_tag_in_scope(tag);
  }

  tok = skip_tk(tok, TK_LCURLY);

  bool is_redecl = false;
  if (tag_ty) {
    if (tag_ty->is_constructing)
      error_tok(tag, "nested redefinition of '%.*s'", tag->len, tag->loc);

    if (tag_ty->size >= 0) {
      if (opt_std < STD_C23)
        error_tok(tag, "redefinition of '%.*s'", tag->len, tag->loc);
      is_redecl = true;
    }
  }

  Type *ty;
  if (is_redecl) {
    ty = new_type(kind, -1, 0);
  } else {
    ty = struct_ty_tag(kind, tag, tag_ty);
    if (tag)
      ty->is_constructing = true;
  }

  struct_members(&tok, tok, ty);

  attr_aligned(tok, TK_ATTR, &alt_align);
  bool_attr(tok, TK_ATTR, "packed", &is_packed);
  *rest = tok;

  int pack_align = is_packed ? 1 : pack_stk.cnt ? pack_stk.data[pack_stk.cnt - 1] : 0;

  if (kind == TY_STRUCT)
    ty = struct_decl(ty, alt_align, pack_align);
  else
    ty = union_decl(ty, alt_align, pack_align);

  if (is_redecl) {
    if (!is_record_compat(ty, tag_ty, true))
      error_tok(tag, "struct/union redeclaration mismatch");
    return tag_ty;
  }

  if (tag)
    ty->is_constructing = false;

  for (Type *t = ty->decl_next; t;) {
    Type *t2 = t;
    t = t->decl_next;

    int align = t2->align;
    new_derived_type(t2, t2->qual, ty);
    t2->align = MAX(t2->align, align);
  }
  return ty;
}

static int64_t member_align(Member *mem, int pack_align) {
  if (mem->is_packed)
    return 1;
  if (pack_align > 0 && pack_align < mem->ty->align)
    return pack_align;
  return mem->ty->align;
}

static Type *struct_decl(Type *ty, int align, int pack_align) {
  int64_t bits = 0;

  for (Member *mem = ty->members; mem; mem = mem->next) {
    int64_t mem_align = member_align(mem, pack_align);

    // AArch64 では、名前のないビットフィールド（幅 0 を含む）の型も構造体の境界に効く。
    // x86-64 SysV では効かない。Pi 5 の GCC 14 の動作に合わせた（test-a64/layout.c で確認）。
    // TODO: AAPCS64 の該当条項を確認して、ここに出典を書く
    align = MAX(align, mem_align);
    align = MAX(align, mem->alt_align);
    if (mem->alt_align)
      if (mem->alt_align > mem->ty->align ||
          (mem->ty->kind != TY_STRUCT && mem->ty->kind != TY_UNION))
        bits = align_to(bits, mem->alt_align * 8);

    if (mem->is_bitfield) {
      if (mem->bit_width == 0) {
        bits = align_to(bits, mem->ty->size * 8);
        continue;
      }
      if (mem->is_packed || pack_align) {
        int64_t ceil = align_to(bits + mem->bit_width, 8);
        for (int64_t rsz = 8; rsz <= 64; rsz *= 2) {
          if (ceil % rsz != 0)
            break;
          int64_t mofs = (ceil - rsz) / 8;
          if (mofs * 8 > bits)
            continue;
          mem->offset = mofs;
          mem->is_aligned_bitfield = true;
          break;
        }
        if (!mem->is_aligned_bitfield)
          mem->offset = bits / 8;
      } else {
        int64_t bsz = mem->ty->size * 8;
        if (bits / bsz != (bits + mem->bit_width - 1) / bsz)
          bits = align_to(bits, bsz);
        mem->offset = bits / bsz * mem->ty->size;
        mem->is_aligned_bitfield = true;
      }

      mem->bit_offset = bits - mem->offset * 8;
      bits += mem->bit_width;
      continue;
    }
    bits = align_to(bits, mem_align * 8);
    mem->offset = bits / 8;

    if (mem->ty->size < 0) {
      if (!mem->next && ty->is_flexible)
        break;
      internal_error();
    }
    bits += mem->ty->size * 8;
  }

  if (!align && pack_align > 0) {
    ty->align = 1;
    ty->size = align_to(bits, pack_align * 8) / 8;
  } else {
    ty->align = MAX(align, 1);
    ty->size = align_to(bits, ty->align * 8) / 8;
  }
  return ty;
}

static Type *union_decl(Type *ty, int align, int pack_align) {
  for (Member *mem = ty->members; mem; mem = mem->next) {
    int64_t mem_align = member_align(mem, pack_align);

    // 名前のないビットフィールドも境界に効く（struct_decl と同じ）
    align = MAX(align, mem_align);
    align = MAX(align, mem->alt_align);
    int64_t sz;
    if (mem->is_bitfield)
      sz = align_to(mem->bit_width, 8) / 8;
    else
      sz = mem->ty->size;
    ty->size = MAX(ty->size, sz);
  }
  ty->align = MAX(align, 1);
  ty->size = align_to(MAX(ty->size, 0), ty->align);
  return ty;
}

Member *get_struct_member(Type *ty, Token *tok) {
  for (Member *mem = ty->members; mem; mem = mem->next) {
    if (mem->name) {
      if (equal_tok(mem->name, tok))
        return mem;
    } else {
      if ((mem->ty->kind == TY_STRUCT || mem->ty->kind == TY_UNION) &&
          get_struct_member(mem->ty, tok))
        return mem;
    }
  }
  return NULL;
}

Node *struct_ref(Node *node, Token *tok) {
  add_type(node);
  if (node->ty->kind != TY_STRUCT && node->ty->kind != TY_UNION)
    error_tok(node->tok, "not a struct nor a union");

  Type *ty = node->ty;
  bool is_nonlval = node->is_nonlval;

  for (;;) {
    Member *mem = get_struct_member(ty, tok);
    if (!mem)
      error_no_member(tok, ty);
    node = new_unary(ND_MEMBER, node, tok);
    node->m.member = mem;

    ty = node->ty = add_qual(ty->qual & (Q_CONST | Q_VOLATILE), mem->ty, NULL);

    if (mem->name)
      break;
  }
  node->is_nonlval = is_nonlval;
  return node;
}
