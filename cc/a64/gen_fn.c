// コード生成: 関数（引数の受け取り、フレーム、レジスタを割り当てる変数選び）

#include "../gen_int.h"

static const char x19[] = "x19";
TLS static int lvar_base;     // lvar_ptr から下で、局所変数より上に取ってある量

// 関数の入口で、レジスタで渡された引数を局所変数に保存する
static void store_params(Obj *fn) {
  char buf[STRBUF_SZ];

  for (Obj *var = fn->ty->param_list; var; var = var->param_next) {
    if (var->pass_by_stack || var->is_zero_sized_arg || var->pass_by_ref)
      continue;

    Type *ty = var->ty;
    ArgInfo ai = gen_classify(ty);
    if (var->reg) {
      // レジスタに置いた引数
      if (var->reg >= REG_FP_BASE) {
        Printftn("fmov %s, %s", var_reg_name(var, ty->size), freg(var->arg_reg, ty->size));
      } else {
        char w[8], x[8];
        snprintf(w, sizeof(w), "w%d", var->reg);
        snprintf(x, sizeof(x), "x%d", var->reg);
        set_var_reg(w, x, ty, xreg[var->arg_reg]);
      }
      continue;
    }
    if (ai.cls == AC_HFA || (ai.cls == AC_GP && ai.nreg != 1))
      pin_var(var);
    switch (ai.cls) {
    case AC_FP:
      Printftn("str %s, %s", freg(var->arg_reg, ty->size),
               mem_op(buf, var->ofs, var->ptr, ty->size, "x16"));
      continue;
    case AC_HFA:
      add_imm("x16", var->ptr, var->ofs);
      for (int i = 0; i < ai.nreg; i++)
        Printftn("str %s, [x16, #%d]", freg(var->arg_reg + i, ai.elem_sz), i * ai.elem_sz);
      continue;
    case AC_GP:
      add_imm("x16", var->ptr, var->ofs);
      for (int i = 0; i < ai.nreg; i++)
        store_gp_exact(xreg[var->arg_reg + i], "x16", i * 8, MIN(8, ty->size - i * 8));
      continue;
    case AC_REF:
      internal_error();
    }
  }

  // ポインタで渡された構造体を、局所変数にコピーする（引数レジスタをすべて保存した後）
  for (Obj *var = fn->ty->param_list; var; var = var->param_next) {
    if (!var->pass_by_ref)
      continue;
    const char *src;
    if (var->arg_reg >= 0) {
      src = xreg[var->arg_reg];
    } else {
      Printftn("ldr x15, %s", mem_op(buf, var->stack_offset + 16, x29, 8, "x16"));
      src = "x15";
    }
    add_imm("x14", var->ptr, var->ofs);
    gen_mem_copy(src, "x14", var->ty->size);
  }
}

// 関数の本体（プロローグからエピローグまで）を生成する。レジスタ割り当ての下見でも使う
TLS static bool reg_used[REG_FP_BASE + 32];

// レジスタに置いた変数のための、呼び出し先保存レジスタ（x21〜x28、d8〜d15）。返すのは数
static int list_saved_regs(int regs[16]) {
  int n = 0;
  for (int r = 21; r <= 28; r++)
    if (reg_used[r])
      regs[n++] = r;
  for (int r = 8; r <= 15; r++)
    if (reg_used[REG_FP_BASE + r])
      regs[n++] = REG_FP_BASE + r;
  return n;
}

// op（str・ldr）で、退避場所 -ofs から並べて退避・復元する
static void gen_saved_regs(const char *op, const int *regs, int n, int ofs) {
  char buf[STRBUF_SZ];
  for (int i = 0; i < n; i++)
    Printftn("%s %c%d, %s", op, regs[i] >= REG_FP_BASE ? 'd' : 'x', regs[i] % REG_FP_BASE,
             mem_op(buf, -ofs + 8 * i, lvar_ptr, 8, "x17"));
}

// 可変長引数の関数: 汎用レジスタ 8 本 × 8 バイト、SIMD レジスタ 8 本 × 16 バイトの保存領域に書く
static void gen_va_save(void) {
  add_imm("x16", lvar_ptr, va_gr_top_ofs - 64);
  for (int i = 0; i < 8; i += 2)
    Printftn("stp x%d, x%d, [x16, #%d]", i, i + 1, i * 8);
  add_imm("x16", lvar_ptr, va_vr_top_ofs - 128);
  for (int i = 0; i < 8; i += 2)
    Printftn("stp q%d, q%d, [x16, #%d]", i, i + 1, i * 16);
}

void gen_fn_code(Obj *fn) {
  int gp_count = 0, fp_count = 0;
  int arg_stk_size = calling_convention(fn->ty->param_list, &gp_count, &fp_count);

  int lvar_align = get_lvar_align(fn->ty->scopes, 16);
  lvar_ptr = (lvar_align > 16) ? x19 : x29;
  lvar_base = (lvar_ptr == x29) ? 16 : 0;
  codegen_fn = fn;
  rtn_label = count();

  // プロローグ
  Printstn("stp x29, x30, [sp, #-16]!");
  Printstn("mov x29, sp");
  Printstn("stp x19, x20, [sp, #-16]!");
  if (lvar_align > 16) {
    Printstn("mov x16, sp");
    Printftn("and x16, x16, #-%d", lvar_align);
    Printstn("mov sp, x16");
    Printstn("mov x19, sp");
  }

  // フレームの確保と BUF の位置は、関数の終わりで決まる
  long stack_alloc_loc = resrvln();

  lvar_stk_sz = lvar_base;
  tmpbuf_sz = 0;

  if (fn->ty->is_variadic) {
    // 汎用レジスタ 8 本 × 8 バイト、SIMD レジスタ 8 本 × 16 バイトの保存領域
    va_gr_top_ofs = -lvar_stk_sz;
    va_vr_top_ofs = -(lvar_stk_sz + 64);
    lvar_stk_sz += 64 + 128;
    va_gp_named = gp_count;
    va_fp_named = fp_count;
    va_stack_ofs = 16 + arg_stk_size;
  }

  if (fn->dealloc_vla)
    vla_base_ofs = lvar_stk_sz += 8;

  bool rtn_by_stk = is_mem_rtn(fn->ty->return_ty);
  if (rtn_by_stk)
    rtn_ptr_ofs = lvar_stk_sz += 8;

  int save_regs[16];
  int nsave = list_saved_regs(save_regs);
  int save_ofs = lvar_stk_sz += 8 * nsave;

  lvar_stk_sz = assign_lvar_offsets(fn->ty->scopes, lvar_stk_sz);
  peak_stk_usage = lvar_stk_sz = align_to(lvar_stk_sz, 8);

  char buf[STRBUF_SZ];

  if (fn->ty->is_variadic)
    gen_va_save();

  if (fn->dealloc_vla) {
    Printstn("mov x16, sp");
    Printftn("str x16, %s", mem_op(buf, -vla_base_ofs, lvar_ptr, 8, "x17"));
  }

  if (rtn_by_stk)
    Printftn("str x8, %s", mem_op(buf, -rtn_ptr_ofs, lvar_ptr, 8, "x17"));

  gen_saved_regs("str", save_regs, nsave, save_ofs);

  store_params(fn);

  // 本体
  bool is_reach = gen_reachable_stmt(fn->body);

  if (is_reach && !strcmp(fn->name, "main"))
    Printstn("mov w0, #0");

  // エピローグ
  Printfsn(".L.rtn.%" PRIi64 ":", rtn_label);
  gen_saved_regs("ldr", save_regs, nsave, save_ofs);
  Printstn("ldp x19, x20, [x29, #-16]");
  Printstn("mov sp, x29");
  Printstn("ldp x29, x30, [sp], #16");
  Printstn("ret");

  if (tmp_stack.depth != 0)
    internal_error();

  int64_t frame = align_to(peak_stk_usage + tmpbuf_sz, 16);
  capture_begin();
  if (frame) {
    add_imm("sp", lvar_ptr, -frame);
    if (tmpbuf_sz)
      Printstn("mov x20, sp");
  }
  insert_captured(stack_alloc_loc);
}

static void clear_reg_info(Scope *sc) {
  for (Obj *var = sc->locals; var; var = var->next) {
    var->reg = 0;
    var->reg_pinned = false;
    var->reg_weight = 0;
  }
  for (Scope *sub = sc->children; sub; sub = sub->sibling_next)
    clear_reg_info(sub);
}

static bool is_reg_candidate(Obj *var, bool *is_fp) {
  if (var->kind != OBJ_LOCAL || var->reg_pinned || var->reg_weight < 2)
    return false;
  if (var->pass_by_stack || var->pass_by_ref || var->is_zero_sized_arg)
    return false;
  Type *ty = var->ty;
  if (ty->qual & (Q_VOLATILE | Q_ATOMIC))
    return false;
  if (ty->kind == TY_FLOAT || ty->kind == TY_DOUBLE) {
    *is_fp = true;
    return true;
  }
  *is_fp = false;
  return (is_integer(ty) || ty->kind == TY_PTR) && ty->kind != TY_BITINT && ty->size <= 8;
}

static void collect_candidates(Scope *sc, Obj **list, int *n, int max) {
  for (Obj *var = sc->locals; var; var = var->next) {
    bool fp;
    if (*n < max && is_reg_candidate(var, &fp))
      list[(*n)++] = var;
  }
  for (Scope *sub = sc->children; sub; sub = sub->sibling_next)
    collect_candidates(sub, list, n, max);
}

// 下見のコード生成で調べ、使われる回数の多い局所変数からレジスタを割り当てる
void reg_select(Obj *fn) {
  memset(reg_used, 0, sizeof(reg_used));
  clear_reg_info(fn->ty->scopes);

  FILE *real = output_file;
  char *buf = NULL;
  size_t len = 0;
  output_file = open_memstream(&buf, &len);
  reg_analysis = true;
  reg_disable = false;
  loop_depth = 0;
  gen_fn_code(fn);
  reg_analysis = false;
  fclose(output_file);
  free(buf);
  output_file = real;
  if (reg_disable)
    return;

  enum { MAX_CAND = 1024 };
  Obj *cand[MAX_CAND];
  int n = 0;
  collect_candidates(fn->ty->scopes, cand, &n, MAX_CAND);
  // 重い順（同じなら宣言の順）
  for (int i = 1; i < n; i++)
    for (int j = i; j > 0 && cand[j - 1]->reg_weight < cand[j]->reg_weight; j--) {
      Obj *t = cand[j];
      cand[j] = cand[j - 1];
      cand[j - 1] = t;
    }
  int next_gp = 21, next_fp = 8;
  for (int i = 0; i < n; i++) {
    bool fp;
    is_reg_candidate(cand[i], &fp);
    if (fp && next_fp <= 15) {
      cand[i]->reg = REG_FP_BASE + next_fp++;
      reg_used[cand[i]->reg] = true;
    } else if (!fp && next_gp <= 28) {
      cand[i]->reg = next_gp++;
      reg_used[cand[i]->reg] = true;
    }
  }
}
