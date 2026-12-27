// 中間表現: 番地、読み書き、構造体のコピー、ビットフィールド

#include "ir_int.h"

static uint8_t ir_tbaa(Type *ty);

static IrInst *ir_sym_addr(Obj *var) {
  if (var->kind == OBJ_TLS) {
    // local-exec・initial-exec だけ（TLS ディスクリプタと emulated TLS は関数を呼ぶ）
    if (opt_fpic || opt_femulated_tls)
      ir_unsupported();
    // スレッドポインタを別の命令にして、関数の中で 1 回にまとめ、ループの外にも出せるようにする（2026-11-16。
    // 前は変数を使うたびに mrs・add・add・mov の 4 命令を、ループの中でもくり返していた）
    IrInst *in = ir_new(IR_TLSADDR);
    in->a = ir_emit(ir_new(IR_TP));
    in->sym = var;
    return ir_emit(in);
  }
  IrInst *in = ir_new(IR_GADDR);
  in->sym = var;
  return ir_emit(in);
}

// 左辺値のアドレス
IrInst *ir_addr(Node *node) {
  switch (node->kind) {
  case ND_VAR: {
    Obj *var = node->m.var;
    if (var->kind == OBJ_LOCAL) {
      if (ir_is_ssa_var(var))
        ir_unsupported();  // (int){3} = 5 など、レジスタに置いた変数の番地（今までのコード生成で）
      IrInst *in = ir_new(IR_LADDR);
      in->imm = ir_slot(var);
      return ir_emit(in);
    }
    if (var->kind == OBJ_INDIR)
      ir_unsupported();
    return ir_sym_addr(var);
  }
  case ND_DEREF:
    return ir_expr(node->m.lhs);
  case ND_MEMBER: {
    if (node->m.member->is_bitfield)
      ir_unsupported();
    IrInst *base = ir_addr(node->m.lhs);
    if (!node->m.member->offset)
      return base;
    return ir_bin(IR_ADD, base, ir_const(node->m.member->offset));
  }
  case ND_COMMA:
  case ND_CHAIN:
    ir_expr(node->m.lhs);
    return ir_addr(node->m.rhs);
  case ND_ASSIGN:
  case ND_COND:
  case ND_CAST:
  case ND_FUNCALL:
  case ND_STMT_EXPR:
    // 構造体の値はアドレス（今までのコード生成の gen_addr と同じ）
    if (node->ty->kind == TY_STRUCT || node->ty->kind == TY_UNION)
      return ir_expr(node);
    ir_unsupported();
  default:
    ir_unsupported();
  }
}

IrInst *ir_load(IrInst *addr, Type *ty) {
  if (ir_aggregate_ty(ty))
    return addr; // 配列・構造体・関数の「値」はアドレス
  if (!ir_value_ty(ty))
    ir_unsupported();
  IrInst *in = ir_new(IR_LOAD);
  ir_set_class(in, ty);
  in->a = addr;
  in->size = ty->size;
  in->sign = ir_is_signed(ty);
  in->vol = (ty->qual & (Q_VOLATILE | Q_ATOMIC)) != 0;
  in->acq = (ty->qual & Q_ATOMIC) != 0;
  in->tbaa = ir_tbaa(ty);
  return ir_emit(in);
}

// 型の組（2026-11-16）: 大きさの同じ整数（符号は問わない）、ポインタ、float、double。char・_Bool・
// 構造体などは 0（何とでも重なる。char で読み書きするのは C で許されている）
static uint8_t ir_tbaa(Type *ty) {
  if (!opt_strict_aliasing)
    return 0;
  switch (ty->kind) {
  case TY_SHORT: case TY_INT: case TY_LONG: case TY_LONGLONG:
    return ty->size == 2 ? 1 : ty->size == 4 ? 2 : ty->size == 8 ? 3 : 0;
  case TY_PTR: case TY_NULLPTR:
    return 4;
  case TY_FLOAT:
    return 5;
  case TY_DOUBLE:
    return 6;
  default:
    return 0;
  }
}

IrInst *ir_store(IrInst *addr, IrInst *val, Type *ty) {
  if (!ir_value_ty(ty))
    ir_unsupported();
  IrInst *in = ir_new(IR_STORE);
  in->a = addr;
  in->b = val;
  in->size = ty->size;
  in->vol = (ty->qual & (Q_VOLATILE | Q_ATOMIC)) != 0;
  in->tbaa = ir_tbaa(ty);
  return ir_emit(in);
}

static Type *ir_canon_type(Type *ty) {
  while (ty->origin)
    ty = ty->origin;
  return ty;
}

// 左辺値 lv を含む、いちばん外の構造体・共用体の型（p->a[i].x なら *p の型）。ポインタの値から始まる所で止まる。なければ NULL。
// 途中に共用体があれば *un
static Type *ir_outer_struct(Node *lv, bool *un) {
  Type *outer = NULL;
  for (;;) {
    if (lv->kind == ND_MEMBER) {
      lv = lv->m.lhs;
      outer = ir_canon_type(lv->ty);
      *un |= outer->kind == TY_UNION;
    } else if (lv->kind == ND_DEREF) {
      Node *p = lv->m.lhs;
      while (p->kind == ND_ADD || p->kind == ND_SUB)      // a[i] は *((要素 *)a + i)
        p = p->m.lhs;
      if (p->kind != ND_CAST || p->m.lhs->ty->kind != TY_ARRAY || p->ty->kind != TY_PTR || !is_compatible(p->ty->base, p->m.lhs->ty->base))
        return outer;
      p = p->m.lhs;
      if (p->kind != ND_MEMBER && p->kind != ND_DEREF)
        return outer;
      lv = p;
    } else {
      return outer;
    }
  }
}

// 読み書き mem に、左辺値 lv の構造体の目印を付ける（ir_may_alias が見る）
IrInst *ir_tag_member(IrInst *mem, Node *lv) {
  // 配列・構造体の「値」はアドレスなので、mem は番地を作る命令（ポインタの読み出しのこともある）
  if (!mem || (mem->op != IR_LOAD && mem->op != IR_STORE) || ir_aggregate_ty(lv->ty))
    return mem;
  if (lv->kind == ND_MEMBER && !lv->m.member->is_bitfield && lv->m.lhs->ty->kind == TY_STRUCT) {
    mem->mem_struct = ir_canon_type(lv->m.lhs->ty);
    mem->mem_off = lv->m.member->offset;
  }
  if (opt_strict_aliasing) {
    bool un = false;
    mem->base_ty = ir_outer_struct(lv, &un);
    if (un)
      mem->tbaa = 0;    // 共用体のメンバーどうしは、型が違っても同じ場所（読み替え。2026-12-28）
  }
  return mem;
}

static Member *ir_bitfield(Node *node) {
  Member *mem = node->m.member;
  if (!mem->is_aligned_bitfield || mem->ty->kind == TY_BITINT || !ir_scalar_ty(mem->ty))
    ir_unsupported();
  return mem;
}

static int ir_bf_unit(Member *mem) {
  return next_pow_of_two(mem->bit_offset + mem->bit_width) / 8;
}

// v の下位 width ビットを、型に合わせて拡張する
static IrInst *ir_bf_extend(IrInst *v, int width, bool sign) {
  if (width >= 64)
    return v;
  IrInst *l = ir_bin(IR_SHL, v, ir_const(64 - width));
  return ir_bin(sign ? IR_SAR : IR_SHR, l, ir_const(64 - width));
}

IrInst *ir_bitfield_load(Node *node, IrInst *addr) {
  Member *mem = ir_bitfield(node);
  int sz = ir_bf_unit(mem);
  bool sign = ir_is_signed(mem->ty);
  IrInst *ld = ir_new(IR_LOAD);
  ld->a = addr;
  ld->size = sz;
  ld->sign = mem->bit_width == sz * 8 && sign;
  ld->vol = (node->ty->qual & Q_VOLATILE) != 0;
  ir_emit(ld);
  if (mem->bit_width == sz * 8)
    return ld;
  // (ld << (64 - 幅 - 位置)) >> (64 - 幅)（2026-12-18。前は先に位置だけ右へずらしていて、3 命令になった。
  // ir_fold_bfx が 1 命令の ubfx・sbfx にする）
  int l = 64 - mem->bit_width - mem->bit_offset;
  IrInst *v = l ? ir_bin(IR_SHL, ld, ir_const(l)) : ld;
  return ir_bin(sign ? IR_SAR : IR_SHR, v, ir_const(64 - mem->bit_width));
}

// 書き込み、式の値（書いた値を幅で切り詰めて拡張したもの）を返す
IrInst *ir_bitfield_store(Node *node, IrInst *addr, IrInst *val) {
  Member *mem = ir_bitfield(node);
  int sz = ir_bf_unit(mem);
  IrInst *st = ir_new(IR_STORE);
  st->a = addr;
  st->size = sz;
  st->vol = (node->ty->qual & Q_VOLATILE) != 0;
  if (mem->bit_width == sz * 8) {
    st->b = val;
  } else {
    int64_t mask = (int64_t)((1ULL << mem->bit_width) - 1);
    IrInst *old = ir_new(IR_LOAD);
    old->a = addr;
    old->size = sz;
    old->vol = st->vol;
    ir_emit(old);
    IrInst *cleared = ir_bin(IR_AND, old, ir_const((int64_t)~((uint64_t)mask << mem->bit_offset)));
    IrInst *ins = ir_bin(IR_AND, val, ir_const(mask));
    if (mem->bit_offset)
      ins = ir_bin(IR_SHL, ins, ir_const(mem->bit_offset));
    st->b = ir_bin(IR_OR, cleared, ins);
  }
  ir_emit(st);
  return ir_bf_extend(val, mem->bit_width, ir_is_signed(mem->ty));
}

IrInst *ir_read_lvalue(Node *lv, IrInst **addr) {
  if (ir_is_bitfield(lv)) {
    *addr = ir_bitfield_unit_addr(lv);
    return ir_bitfield_load(lv, *addr);
  }
  if (ir_is_ssa_node(lv)) {
    *addr = NULL;
    return ir_read_var(lv->m.var, ir_cur);
  }
  *addr = ir_addr(lv);
  return ir_tag_member(ir_load(*addr, lv->ty), lv);
}

void ir_write_lvalue(Node *lv, IrInst *addr, IrInst *val) {
  if (ir_is_bitfield(lv))
    ir_bitfield_store(lv, addr, val);
  else if (ir_is_ssa_node(lv))
    ir_write_var(lv->m.var, ir_cur, val);
  else
    ir_tag_member(ir_store(addr, val, lv->ty), lv);
}
