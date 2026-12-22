// 型: 型が合うか

#include "type_int.h"

static bool match_enum_val(EnumVal **e, int64_t val, Token *name) {
  for (EnumVal *ev = *e; ev; ev = ev->next) {
    if ((ev->val == val) && equal_tok(ev->name, name)) {
      if (ev == *e)
        (*e) = (*e)->next;
      return true;
    }
  }
  return false;
}

static bool is_enum_compat(EnumVal *ev1, EnumVal *ev2) {
  int64_t cnt = 0;
  for (EnumVal *ev = ev2; ev; ev = ev->next)
    cnt++;

  for (; ev1; ev1 = ev1->next) {
    if (!match_enum_val(&ev2, ev1->val, ev1->name))
      return false;
    cnt--;
  }
  return !cnt;
}

static bool is_tag_compat(Type *t1, Type *t2) {
  return opt_std >= STD_C23 && t1->tag && t2->tag && equal_tok(t1->tag, t2->tag);
}

static bool is_qual_compat(Type *t1, Type *t2) {
  return get_elem(t1)->qual == get_elem(t2)->qual;
}

bool is_record_compat(Type *t1, Type *t2, bool is_redecl) {
  if (t1->size < 0 ||
      t2->size < 0 ||
      t1->align != t2->align ||
      t1->is_flexible != t2->is_flexible)
    return false;

  Member *mem1 = t1->members;
  Member *mem2 = t2->members;
  while (mem1 && mem2) {
    if (mem1->offset != mem2->offset ||
        mem1->alt_align != mem2->alt_align ||
        mem1->is_bitfield != mem2->is_bitfield ||
        mem1->bit_offset != mem2->bit_offset ||
        mem1->bit_width != mem2->bit_width)
      return false;

    if (!mem1->name != !mem2->name)
      return false;
    if (mem1->name && !equal_tok(mem1->name, mem2->name))
      return false;

    Type *t1 = mem1->ty;
    Type *t2 = mem2->ty;
    if (t1->kind != t2->kind)
      return false;

    if (t1->kind == TY_STRUCT || t1->kind == TY_UNION) {
      if (!mem1->name != !t1->tag ||
          !mem2->name != !t2->tag ||
          (t1->tag && !equal_tok(t1->tag, t2->tag)))
        return false;
      if (!is_qual_compat(t1, t2) || !is_record_compat(t1, t2, is_redecl))
        return false;
    } else {
      if (is_redecl)
        if (t1->is_enum != t2->is_enum)
          return false;

      if (!is_compatible2(t1, t2))
        return false;
    }
    mem1 = mem1->next;
    mem2 = mem2->next;
  }
  return !mem1 == !mem2;
}

bool is_compatible2(Type *t1, Type *t2) {
  return is_qual_compat(t1, t2) && is_compatible(t1, t2);
}

bool is_compatible(Type *t1, Type *t2) {
  if (t1->origin)
    t1 = t1->origin;

  if (t2->origin)
    t2 = t2->origin;

  if (t1 == t2)
    return true;

  if (is_array(t1) && is_array(t2)) {
    int64_t *len1 = get_arr_len(t1);
    int64_t *len2 = get_arr_len(t2);

    if (!len1 || !len2 || *len1 == *len2)
      return is_compatible(t1->base, t2->base);
    return false;
  }

  if (t1->kind != t2->kind)
    return false;

  switch (t1->kind) {
  case TY_BITINT:
    if (t1->bit_cnt != t2->bit_cnt)
      return false;
  case TY_PCHAR:
  case TY_CHAR:
  case TY_SHORT:
  case TY_INT:
  case TY_LONG:
  case TY_LONGLONG:
    if (t1->is_enum && t2->is_enum) {
      if (!(t1->is_fixed_enum == t2->is_fixed_enum &&
            is_tag_compat(t1, t2) &&
            is_enum_compat(t1->enums, t2->enums)))
        return false;
    }
    return t1->is_unsigned == t2->is_unsigned;
  case TY_PTR:  return is_compatible2(t1->base, t2->base);
  case TY_FUNC: {
    if (!is_compatible(t1->return_ty, t2->return_ty))
      return false;
    if (t1->is_oldstyle || t2->is_oldstyle)
      return true;
    if (t1->is_variadic != t2->is_variadic)
      return false;
    Obj *p1 = t1->param_list;
    Obj *p2 = t2->param_list;
    for (; p1 && p2; p1 = p1->param_next, p2 = p2->param_next)
      if (!is_compatible(p1->ty, p2->ty))
        return false;
    return p1 == NULL && p2 == NULL;
  }
  case TY_STRUCT:
  case TY_UNION:  return is_tag_compat(t1, t2) && is_record_compat(t1, t2, false);
  }
  return false;
}
