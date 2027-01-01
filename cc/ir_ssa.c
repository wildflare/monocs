// 中間表現: SSA の構築（Braun et al.）、型、局所変数

#include "ir_int.h"

void ir_write_var(Obj *var, IrBlock *bb, IrInst *val) {
  for (int i = 0; i < bb->ndefs; i++)
    if (bb->defs[i].var == var) {
      bb->defs[i].val = val;
      return;
    }
  bb->defs = ir_grow(bb->defs, &bb->capdefs, bb->ndefs + 1, sizeof(IrDef));
  bb->defs[bb->ndefs++] = (IrDef){var, val};
}

static IrInst *ir_try_remove_trivial_phi(IrInst *phi) {
  IrInst *same = NULL;
  for (int i = 0; i < phi->nargs; i++) {
    IrInst *op = ir_resolve(phi->args[i]);
    if (op == same || op == phi)
      continue;
    if (same)
      return phi;
    same = op;
  }
  if (!same) {
    same = ir_new(IR_UNDEF);
    same->fp = phi->fp;
    same->fsz = phi->fsz;
    ir_prepend(phi->bb, same);
  }
  phi->repl = same;
  ir_repl_pending = true;
  return same;
}

static IrInst *ir_add_phi_operands(Obj *var, IrInst *phi) {
  for (int i = 0; i < phi->bb->npreds; i++)
    ir_add_arg(phi, ir_read_var(var, phi->bb->preds[i]));
  return ir_try_remove_trivial_phi(phi);
}

static IrInst *ir_new_phi(IrBlock *bb) {
  IrInst *phi = ir_new(IR_PHI);
  ir_prepend(bb, phi);
  return phi;
}

IrInst *ir_read_var(Obj *var, IrBlock *bb) {
  for (int i = 0; i < bb->ndefs; i++)
    if (bb->defs[i].var == var)
      return ir_resolve(bb->defs[i].val);
  IrInst *val;
  if (!bb->sealed) {
    val = ir_new_phi(bb);
    ir_set_class(val, var->ty);
    bb->incomplete = ir_grow(bb->incomplete, &bb->capincomplete, bb->nincomplete + 1, sizeof(IrDef));
    bb->incomplete[bb->nincomplete++] = (IrDef){var, val};
  } else if (bb->npreds == 0) {
    val = ir_new(IR_UNDEF);
    ir_set_class(val, var->ty);
    ir_prepend(bb, val);
  } else if (bb->npreds == 1) {
    val = ir_read_var(var, bb->preds[0]);
  } else {
    IrInst *phi = ir_new_phi(bb);
    ir_set_class(phi, var->ty);
    ir_write_var(var, bb, phi);
    val = ir_add_phi_operands(var, phi);
  }
  ir_write_var(var, bb, val);
  return val;
}

void ir_seal(IrBlock *bb) {
  if (bb->sealed)
    return;
  bb->sealed = true;
  for (int i = 0; i < bb->nincomplete; i++)
    ir_add_phi_operands(bb->incomplete[i].var, bb->incomplete[i].val);
  bb->nincomplete = 0;
}

//
// 型
//

// アトミック操作（IR_CAS・IR_XCHG）で扱える型: 整数・ポインタ（_Atomic でもよい。float・double は今までのコード生成）
static bool ir_atomic_ty(Type *ty) {
  if (ty->kind == TY_PTR)
    return true;
  return is_integer(ty) && ty->kind != TY_BITINT && ty->size <= 8;
}

// 値を型に合わせた形にする
IrInst *ir_normalize(IrInst *v, Type *ty) {
  if (ir_fp_ty(ty))
    return v;
  if (ty->kind == TY_BOOL)
    return ir_un(IR_BOOL, v);
  if (ty->kind == TY_PTR || ty->size >= 8)
    return v;
  return ir_ext(v, ty->size, ir_is_signed(ty));
}

//
// 局所変数
//

// 変数の場所を決まったオフセットにする（スタックで渡された引数: x29 + 16 からの正のオフセット。2026-11-21）
// 関数の番号（ir_gen_fn ごとに増やす）。変数の番号（Obj の id）で引く表に覚えた場所は、番号が同じときだけ使う
// （2026-11-27。前は ir_slot が変数ごとに全部の場所を順に比べていた。2027-01-01 に Obj の中から表に移した: 展開する関数の
// 構文木を、ほかの関数を作る間は読むだけにする。docs/slimcc-compile-speed.md の 12）
TLS int64_t ir_slot_gen;
typedef struct { int64_t gen; int ofs; } SlotMemo;
TLS static SlotMemo *slot_memo;
TLS static int cap_slot_memo;

void ir_slot_reset(void) {
  free(slot_memo);
  slot_memo = NULL;
  cap_slot_memo = 0;
}

// 覚えた場所。まだなければ NULL
static const int *ir_slot_known(Obj *var) {
  if (var->id)
    return var->id < cap_slot_memo && slot_memo[var->id].gen == ir_slot_gen ? &slot_memo[var->id].ofs : NULL;
  for (int i = 0; i < ir_nslots; i++)     // 中間表現が作った変数（少ない）
    if (ir_slots[i].var == var)
      return &ir_slots[i].ofs;
  return NULL;
}

static void ir_slot_add(Obj *var, int ofs) {
  bool known = ir_slot_known(var);        // 同じ変数を 2 回足したら、最初の場所を返す
  ir_slots = ir_grow(ir_slots, &ir_capslots, ir_nslots + 1, sizeof(IrSlot));
  ir_slots[ir_nslots++] = (IrSlot){var, ofs};
  if (known || !var->id)
    return;
  if (var->id >= cap_slot_memo) {
    int cap = MAX(var->id + 64, cap_slot_memo * 2);
    slot_memo = realloc(slot_memo, cap * sizeof(SlotMemo));
    memset(slot_memo + cap_slot_memo, 0, (cap - cap_slot_memo) * sizeof(SlotMemo));
    cap_slot_memo = cap;
  }
  slot_memo[var->id] = (SlotMemo){ir_slot_gen, ofs};
}
TLS bool ir_has_fsqrt;   // この関数で IR_FSQRT を作った（ir_mark_sqrt）

void ir_slot_at(Obj *var, int ofs) {
  ir_slot_add(var, ofs);
}

int ir_slot(Obj *var) {
  const int *known = ir_slot_known(var);
  if (known)
    return *known;
  if (var->ty->kind == TY_VLA || var->ty->size < 0)
    ir_unsupported();
  int align = MAX(var->ty->align, var->alt_align);
  if (align > 16)
    ir_unsupported();
  ir_frame = align_to(ir_frame + MAX(var->ty->size, 1), MAX(align, 1));
  ir_slot_add(var, -ir_frame);
  return -ir_frame;
}

// 呼び出しの引数の置き場所を決める（1 回だけ）。スタックで渡す量を返す
int ir_call_stk(Node *node) {
  if (!node->call.stk)
    node->call.stk = calling_convention(node->call.args, &(int){0}, &(int){0}) + 1;
  return node->call.stk - 1;
}

static void ir_scan_list(Node *n, IrSet *pinned) {
  for (; n; n = n->next)
    ir_scan_addr(n, pinned);
}

static void ir_pin(Node *lv, IrSet *pinned) {
  // &x、x.member など、変数そのものの場所が要る
  while (lv && (lv->kind == ND_MEMBER || lv->kind == ND_COMMA || lv->kind == ND_CHAIN))
    lv = lv->kind == ND_MEMBER ? lv->m.lhs : lv->m.rhs;
  if (lv && lv->kind == ND_VAR && lv->m.var->kind == OBJ_LOCAL)
    ir_set_add(pinned, lv->m.var);
}

// 関数の中で、SSA にできない（アドレスが要る）局所変数を探す。
// 新しいコード生成が扱う種類の節点だけを辿り、それ以外があれば関数全体を今までのコード生成に任せる
void ir_scan_addr(Node *node, IrSet *pinned) {
  if (!node)
    return;
  if (node->dfr_from || node->dfr_dest)
    ir_unsupported();
  switch (node->kind) {
  case ND_NUM:
  case ND_VAR:
  case ND_BREAK:
  case ND_CONT:
  case ND_NULL_EXPR:
  case ND_NULL_STMT:
  case ND_UNREACHABLE:
  case ND_CASE:
  case ND_DEFAULT:
  case ND_LABEL:
  case ND_GOTO:
    return;
  case ND_SWITCH:
    ir_scan_addr(node->ctrl.cond, pinned);
    ir_scan_addr(node->ctrl.then, pinned);
    return;
  case ND_ASM:
    ir_has_asm = true;
    for (int k = 0; k < 2; k++)
      for (AsmParam *ap = k ? node->gasm.inputs : node->gasm.outputs; ap; ap = ap->next) {
        if (ap->kind == ASMOP_MEM)
          ir_pin(ap->arg, pinned);
        ir_scan_addr(ap->arg, pinned);
      }
    return;
  case ND_ADDR:
  case ND_MEMBER:
    ir_pin(node->m.lhs, pinned);
    ir_scan_addr(node->m.lhs, pinned);
    return;
  case ND_INIT_SEQ:
    if (node->m.var->kind != OBJ_LOCAL)
      ir_unsupported();
    ir_set_add(pinned, node->m.var);
    ir_scan_list(node->m.lhs, pinned);
    return;
  case ND_FUNCALL:
    if (node->call.alloca_args)
      ir_unsupported();
    ir_call_stk(node);      // 展開した先では読むだけになるよう、その関数を作るときに決めておく
    if (node->call.rtn_buf)
      ir_set_add(pinned, node->call.rtn_buf);
    ir_scan_addr(node->call.expr, pinned);
    for (Obj *a = node->call.args; a; a = a->param_next)
      ir_scan_addr(a->arg_expr, pinned);
    return;
  case ND_BLOCK:
  case ND_STMT_EXPR:
    // blk.local_labels は goto の飛び先のラベル（関数本体のものと、GNU の __label__ のもの）。
    // ラベルは節で引くので、どちらもそのまま扱える（defer を越える goto は、別の所で断る）
    if (node->blk.local_labels) {
      ir_lbl_lists = ir_grow(ir_lbl_lists, &ir_caplbl_lists, ir_nlbl_lists + 1, sizeof(Node *));
      ir_lbl_lists[ir_nlbl_lists++] = node->blk.local_labels;
    }
    ir_scan_list(node->blk.body, pinned);
    return;
  case ND_LABEL_VAL:
    ir_has_labelval = true;
    return;
  case ND_GOTO_EXPR:
    ir_has_labelval = true;
    ir_scan_addr(node->m.lhs, pinned);
    return;
  case ND_IF:
  case ND_COND:
    ir_scan_addr(node->ctrl.cond, pinned);
    ir_scan_addr(node->ctrl.then, pinned);
    ir_scan_addr(node->ctrl.els, pinned);
    return;
  case ND_FOR:
    ir_scan_addr(node->ctrl.for_init, pinned);
    ir_scan_addr(node->ctrl.cond, pinned);
    ir_scan_addr(node->ctrl.for_inc, pinned);
    ir_scan_addr(node->ctrl.then, pinned);
    return;
  case ND_DO:
    ir_scan_addr(node->ctrl.cond, pinned);
    ir_scan_addr(node->ctrl.then, pinned);
    return;
  case ND_ADD: case ND_SUB: case ND_MUL: case ND_DIV: case ND_REM:
  case ND_BITAND: case ND_BITOR: case ND_BITXOR: case ND_SHL: case ND_SHR: case ND_SAR:
  case ND_EQ: case ND_NE: case ND_LT: case ND_LE: case ND_GT: case ND_GE:
  case ND_ASSIGN: case ND_ARITH_ASSIGN: case ND_POST_INCDEC:
  case ND_COMMA: case ND_CHAIN: case ND_LOGAND: case ND_LOGOR:
    ir_scan_addr(node->m.lhs, pinned);
    ir_scan_addr(node->m.rhs, pinned);
    return;
  case ND_POS: case ND_NEG: case ND_BITNOT: case ND_BSWAP: case ND_RBIT: case ND_CLZ: case ND_NOT: case ND_CAST: case ND_DEREF:
  case ND_EXPR_STMT: case ND_RETURN:
    ir_scan_addr(node->m.lhs, pinned);
    return;
  case ND_CKD_ARITH:
    if (!ir_ckd_ok(node))
      ir_unsupported();
    ir_scan_addr(node->m.lhs, pinned);
    ir_scan_addr(node->m.rhs, pinned);
    ir_scan_addr(node->m.target, pinned);
    return;
  case ND_VA_ARG:
    if (va_arg_need_copy(node->ty->base))
      ir_unsupported();  // HFA は局所変数に組み立て直す（今までのコード生成で）
    ir_scan_addr(node->m.lhs, pinned);
    return;
  case ND_ALLOCA:
    // __builtin_alloca だけ（2026-11-21。VLA は解放の仕組みがあるので今までのコード生成）
    if (node->m.var)
      ir_unsupported();
    ir_has_alloca = true;
    ir_scan_addr(node->m.lhs, pinned);
    return;
  case ND_VA_COPY:
    ir_scan_addr(node->m.lhs, pinned);
    ir_scan_addr(node->m.rhs, pinned);
    return;
  case ND_CAS:
    if (!ir_atomic_ty(node->cas.addr->ty->base))
      ir_unsupported();
    ir_scan_addr(node->cas.addr, pinned);
    ir_scan_addr(node->cas.old_val, pinned);
    ir_scan_addr(node->cas.new_val, pinned);
    return;
  case ND_EXCH:
    if (!ir_atomic_ty(node->ty))
      ir_unsupported();
    ir_scan_addr(node->m.lhs, pinned);
    ir_scan_addr(node->m.rhs, pinned);
    return;
  default:
    ir_bail_line = 100000 + node->kind;
    longjmp(ir_bail, 1);
  }
}

void ir_collect_vars(Scope *sc, IrSet *pinned) {
  for (Obj *var = sc->locals; var; var = var->next) {
    if (var->kind != OBJ_LOCAL)
      continue;
    if (!ir_value_ty(var->ty) || (var->ty->qual & (Q_VOLATILE | Q_ATOMIC)) || ir_set_has(pinned, var))
      continue;
    ir_set_add(&ir_ssa_vars, var);
  }
  for (Scope *sub = sc->children; sub; sub = sub->sibling_next)
    ir_collect_vars(sub, pinned);
}
