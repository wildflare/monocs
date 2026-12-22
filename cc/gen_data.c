// コード生成: データの出力

#include "gen_int.h"

#define Printfts(str, ...) emit_out("\t" str, __VA_ARGS__)

//
// データとテキストの出力
//
int get_lvar_align(Scope *scp, int32_t align) {
  for (Obj *var = scp->locals; var; var = var->next) {
    if (var->pass_by_stack)
      continue;
    int32_t a2 = get_align(var);
    align = MAX(align, a2);
  }
  for (Scope *sub = scp->children; sub; sub = sub->sibling_next) {
    int32_t a2 = get_lvar_align(sub, align);
    align = MAX(align, a2);
  }
  return align;
}

int assign_lvar_offsets(Scope *sc, int bottom) {
  for (Obj *var = sc->locals; var; var = var->next) {
    if (var->pass_by_stack) {
      var->ofs = var->stack_offset + 16;
      var->ptr = x29;
      continue;
    }
    size_t sz = var->ty->size;
    bottom += sz ? sz : 1;
    bottom = align_to(bottom, get_align(var));
    var->ofs = -bottom;
    var->ptr = lvar_ptr;
  }

  int max_depth = bottom;
  for (Scope *sub = sc->children; sub; sub = sub->sibling_next) {
    int sub_depth = assign_lvar_offsets(sub, bottom);
    if (!opt_reuse_stack || codegen_fn->dont_reuse_stk)
      bottom = max_depth = sub_depth;
    else
      max_depth = MAX(max_depth, sub_depth);
  }
  return max_depth;
}

void emit_symbol2(Obj *var, const char *name, const char *vis) {
  if (var->is_static)
    Printftn(".local \"%s\"", name);
  else if (var->is_weak)
    Printftn(".weak \"%s\"", name);
  else
    Printftn(".globl \"%s\"", name);

  if (vis &&
      (!strcmp(vis, "hidden") || !strcmp(vis, "internal") || !strcmp(vis, "protected")))
    Printftn(".%s \"%s\"", vis, name);

  if (var->alias_name)
    Printftn(".set \"%s\", \"%s\"", name, var->alias_name);
}

static bool is_rodata_obj(Obj *var) {
  if (var->is_string_lit)
    return true;
  if (!is_const_var(var))
    return false;
  if (opt_fpic || opt_fpie) {
    if (var->rel)
      return false;
    if (var->section_name)
      return !strcmp(var->section_name, ".interp") ||
             !strncmp(var->section_name, ".note", 5);
  }
  return true;
}

void emit_data(Obj *var) {
  int64_t sz = var->ty->size;
  const char *var_name = gen_symbol(var);

  if (var->ty->kind == TY_ARRAY && sz < 0)
    sz = var->ty->base->size;

  if (opt_femulated_tls && var->kind == OBJ_TLS) {
    char name_t[STRBUF_SZ], name_v[STRBUF_SZ];
    snprintf(name_t, STRBUF_SZ, "__emutls_t.%s", var_name);
    snprintf(name_v, STRBUF_SZ, "__emutls_v.%s", var_name);

    Obj tmp_var = *var;
    tmp_var.kind = OBJ_GLOBAL;
    tmp_var.asm_name = tmp_var.alias_name = NULL;

    emit_symbol(&tmp_var, name_v);
    Printstn(".data");
    Printftn(".size \"%s\", 32", name_v);
    Printstn(".balign 8");
    Printfsn("\"%s\":", name_v);
    Printftn(".quad %" PRIi64, sz);
    Printftn(".quad %d", get_align(var));
    Printstn(".quad 0");
    Printftn(".quad \"%s\"", name_t);

    tmp_var.name = name_t;
    emit_data(&tmp_var);
    return;
  }

  emit_symbol(var, var_name);

  if (!var->init_data &&
      !var->is_static_lvar &&
      var->kind != OBJ_TLS &&
      !(var->is_weak || var->section_name) &&
      (var->is_common || (!var->is_nocommon && opt_fcommon))) {
    Printftn(".comm \"%s\", %" PRIi64 ", %d", var_name, sz, get_align(var));
    return;
  }

  bool use_bss = !var->init_data;
  bool use_rodata = is_rodata_obj(var);

  if (var->section_name)
    Printfts(".section \"%s\"", var->section_name);
  else if (var->kind == OBJ_TLS)
    Printfts(".section .%s", use_bss ? "tbss" : "tdata");
  else if (use_rodata)
    Printsts(".section .rodata");
  else if ((opt_fpic || opt_fpie) && var->rel)
    Printfts(".section .data.rel%s%s", (is_const_var(var) ? ".ro" : ""),
             (opt_fpie ? ".local" : ""));
  else
    Printfts(".section .%s", use_bss ? "bss" : "data");

  if (opt_data_sections && !var->section_name)
    Printf(".\"%s\"", var_name);

  if (var->kind == OBJ_TLS)
    Printf(",\"awT\",%s\n", use_bss ? "@nobits" : "@progbits");
  else if (use_rodata)
    Printssn(",\"a\"");
  else
    Printssn(",\"aw\"");

  Printftn(".type \"%s\", @object", var_name);
  Printftn(".size \"%s\", %" PRIi64, var_name, sz);
  Printftn(".balign %d", get_align(var));
  Printfsn("\"%s\":", var_name);

  if (sz == 0)
    return;

  if (!var->init_data) {
    Printftn(".zero %" PRIi64, sz);
    return;
  }

  Relocation *rel = var->rel;
  for (int pos = 0;;) {
    int rem = (rel ? rel->offset : sz) - pos;

    while (rem > 0) {
      int p2 = rem >= 8 ? 8 : rem >= 4 ? 4 : rem >= 2 ? 2 : 1;
      switch (p2) {
      case 1: Printftn(".byte %" PRIi8, BUFF_CAST(int8_t, &var->init_data[pos])); break;
      case 2: Printftn(".hword %" PRIi16, BUFF_CAST(int16_t, &var->init_data[pos])); break;
      case 4: Printftn(".word %" PRIi32, BUFF_CAST(int32_t, &var->init_data[pos])); break;
      case 8: Printftn(".xword %" PRIi64, BUFF_CAST(int64_t, &var->init_data[pos])); break;
      }
      pos += p2;
      rem -= p2;
    }

    if (!rel)
      break;

    if (rel->var)
      Printftn(".xword \"%s\"+%" PRIi64, gen_symbol(rel->var), rel->addend);
    else
      Printftn(".xword .L.jmp.%" PRIi64 "+%" PRIi64, rel->label->jmp.target->lbl.id,
               rel->addend);

    pos += 8;
    rel = rel->next;
  }
}

void emit_cdtor(const char *sec, uint16_t priority, const char *fn_name) {
  Printfts(".section .%s", sec);
  if (priority)
    Printf(".%" PRIu16, (uint16_t)(priority - 1));
  Printssn(",\"aw\"");
  Printstn(".balign 8");
  Printftn(".xword \"%s\"", fn_name);
}
