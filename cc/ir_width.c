// 中間表現: 32 ビットだけ使う値、番地の形、分岐の畳み込み

#include "ir_int.h"

static bool ir_is_nsw32(IrInst *v) {
  return v->nsw && (v->op == IR_ADD || v->op == IR_SUB || v->op == IR_MUL || v->op == IR_SDIV || v->op == IR_SREM);
}

// in が値 v（in のオペランド）の下位 32 ビットだけを読むか
// int の値 >> 定数（0〜31）で、結果の下位 32 ビットだけが使われるなら、w レジスタの asr にできる（入力の上位を
// 広げなくてよい。2026-12-11。前は入力を sxtw で広げてから x の asr だった）。入力は、広げた形が 32 ビットの
// 符号つきの値そのもの（あふれない int の計算・4 バイトの符号つきの読み出し・4 バイトへの符号つきの拡張）のとき
static bool ir_sar_w_ok(IrInst *in) {
  if (in->op != IR_SAR || in->wform || in->fp || in->b->op != IR_CONST || in->b->imm < 0 || in->b->imm > 31)
    return false;
  IrInst *a = in->a;
  return ir_is_nsw32(a) || (a->op == IR_LOAD && a->size == 4 && a->sign && !a->fp) ||
         (a->op == IR_EXT && a->size == 4 && a->sign) || (a->op == IR_PHI && ir_fits(a, 32, true));
}

static bool ir_use_low32(IrInst *in, IrInst *v) {
  switch (in->op) {
  case IR_SAR:
    return v == in->a && v != in->b && in->low32 && in->w32;
  case IR_STORE:
    return in->b == v && in->a != v && in->c != v && !in->b->fp && in->size <= 4;
  case IR_EXT:
    return in->size <= 4;
  case IR_ADD: case IR_SUB: case IR_MUL: case IR_SDIV: case IR_SREM:
    if (in->wide)
      return true;
    // 4 バイトの読み出し・戻り値（広げないで済ませるための印）は、符号つきの計算の結果も下位 32 ビットだけ
    // 使われるときだけ（でなければ結果を sxtw で広げ直すので、前の ldrsw より 1 命令増える。2026-11-27）
    if ((v->op == IR_LOAD || v->op == IR_CALL) && in->nsw && !in->wform)
      return in->low32;
    return in->nsw || in->wform; // w レジスタの命令にする
  case IR_SHL:
  case IR_ROR:
    return in->wform;
  case IR_NEG: case IR_NOT:
    return in->wform;
  case IR_OR: case IR_XOR:      // 結果の下位 32 ビットは、入力の下位 32 ビットだけで決まる（2026-12-28）
    return in->low32;
  case IR_AND: {      // 相手の上位 32 ビットが 0 なら、この値の上位は結果に出ない（2026-12-22。i & (n - 1) など）
    IrInst *o = v == in->a ? in->b : in->a;
    return in->low32 || (o != v && !o->low32 && ir_fits(o, 32, false));
  }
  case IR_CMP:
  case IR_BOOL:
  case IR_CBR:
    return in->w32;
  // int の戻り値・レジスタで渡す int の引数の上位 32 ビットは、決まっていなくてよい（AAPCS64 の 6.8.2。受け取る側が
  // 広げる。2026-12-27）
  case IR_RET:
    return in->size == 4 && !in->nargs && !in->ty;
  case IR_CALL:
    for (int i = 0; i < in->nargs; i++)
      if (in->args[i] == v && (i >= 64 || !((uint64_t)in->imm >> i & 1)))
        return false;
    return v != in->a;
  case IR_PHI:
    return in->low32;
  case IR_SELECT:     // 選ぶ値（b・c）は phi と同じ。条件（a）は IR_CBR と同じ
    if (v == in->a && v != in->b && v != in->c)
      return in->w32;
    return in->low32 && v != in->a;
  default:
    return false;
  }
}

static bool ir_reads_w(IrInst *in) {
  switch (in->op) {
  case IR_SAR:
    return ir_sar_w_ok(in);
  case IR_CMP:
    return ir_cmp_w(in);
  case IR_BOOL: case IR_CBR: case IR_SELECT:
    return ir_fits(in->a, 32, true) || ir_fits(in->a, 32, false);
  default:
    return false;
  }
}

// 下位 32 ビットだけが使われる値を求める（楽観的に始めて、そうでない使い方を見つけたら外す。phi を通して伝わる）
void ir_mark_low32(void) {
  // 64 ビットの掛け算で、どちらの入力も 32 ビットに収まるもの（Cortex-A53 では mul x より速い。2026-12-22）
  for (int b = 0; b < ir_nblocks; b++)
    if (ir_blocks[b]->reachable)
      for (IrInst *in = ir_blocks[b]->first; in; in = in->next)
        if (in->op == IR_MUL && !in->fp && !in->wform && !in->nsw && !ir_imm_operand(in, in->b))
          in->wide = ir_fits(in->a, 32, false) && ir_fits(in->b, 32, false) ? 1
                     : ir_fits(in->a, 32, true) && ir_fits(in->b, 32, true) ? 2 : 0;
        else if (in->op == IR_UDIV || in->op == IR_UREM)    // 符号なしの割り算も、32 ビットに収まるなら w で（x より 8 サイクルほど速い。2026-12-29）
          in->wide = ir_fits(in->a, 32, false) && ir_fits(in->b, 32, false);
  for (int b = 0; b < ir_nblocks; b++) {
    IrBlock *bb = ir_blocks[b];
    if (bb->reachable)
      for (IrInst *in = bb->first; in; in = in->next) {
        in->w32 = ir_reads_w(in);
        in->low32 = ir_is_nsw32(in) || ((in->op == IR_PHI || in->op == IR_SELECT) && !in->fp) || (in->op == IR_SAR && in->w32) ||
                    (in->op == IR_EXT && in->size == 4) || in->op == IR_AND || in->op == IR_OR || in->op == IR_XOR ||
                    // 4 バイトの読み出し・戻り値（下位 32 ビットだけを使うなら符号拡張しない。2026-11-27）
                    (in->op == IR_LOAD && in->size == 4 && !in->fp) ||
                    (in->op == IR_CALL && in->size == 4 && !in->fp && !in->ty);
      }
  }
  // 印が外れるのは使う側から使われる側へなので、後ろから（ブロックも後ろから）たどる（2026-11-27。ir_dce と同じく
  // 少ない回数で変わらなくなる。行き着く印は同じ）
  for (bool changed = true; changed;) {
    changed = false;
    for (int b = ir_nblocks - 1; b >= 0; b--) {
      IrBlock *bb = ir_blocks[b];
      if (!bb->reachable)
        continue;
      for (IrInst *in = bb->last; in; in = in->prev) {
        IrInst *ops[3] = {in->a, in->b, in->c};
        for (int j = 0; j < 3 + in->nargs; j++) {
          IrInst *v = j < 3 ? ops[j] : in->args[j - 3];
          if (v && v->low32 && !ir_use_low32(in, v)) {
            v->low32 = false;
            changed = true;
          }
        }
      }
    }
  }
  // 来る値がどれも 64 ビットまで広げてある phi は、広げた値のまま（印を外しても命令は増えない）。印が残っていると、その値の
  // 計算の結果を広げるときに x の add 1 つで済まず、add w と sxtw になる（反転したループの while (a[i] < p) i++; など。2026-12-23）
  for (bool changed = true; changed;) {
    changed = false;
    for (int b = 0; b < ir_nblocks; b++) {
      if (!ir_blocks[b]->reachable)
        continue;
      for (IrInst *in = ir_blocks[b]->first; in; in = in->next) {
        if (in->op != IR_PHI || !in->low32)
          continue;
        bool full = true;
        for (int k = 0; k < in->nargs && full; k++)
          full = in->args[k] == in || !in->args[k]->low32;
        if (full) {
          in->low32 = false;
          changed = true;
        }
      }
    }
  }
}

// 添字にするためだけに sxtw で広げる int の計算（a[(x + d) >> 16] など）は、広げずに ldr x, [a, w, sxtw #3] で読む（2026-12-28）。
// A53 では、sxtw の入力は 1 サイクル早く要るので、命令が 1 つ減るだけでなく 2 サイクル速い（実機で測った）
static bool ir_index_use(IrInst *in, IrInst *v) {
  return (in->op == IR_LOAD || in->op == IR_STORE) && in->c == v && in->a != v && in->b != v && !in->acq;
}

void ir_index_sxtw(void) {
  // 印: 1 は添字に使う、2 は広げた値が要る
  uint8_t *m = ir_alloc(ir_nvals + 1);
  for (int b = 0; b < ir_nblocks; b++)
    for (IrInst *in = ir_blocks[b]->reachable ? ir_blocks[b]->first : NULL; in; in = in->next) {
      IrInst *ops[3] = {in->a, in->b, in->c};
      for (int j = 0; j < 3 + in->nargs; j++) {
        IrInst *v = j < 3 ? ops[j] : in->args[j - 3];
        if (!v || v->low32 || v->id > ir_nvals)
          continue;
        if (ir_index_use(in, v))
          m[v->id] |= 1;
        else if (!ir_use_low32(in, v) || (ir_is_nsw32(in) && !in->low32))
          m[v->id] |= 2;
      }
    }
  for (int b = 0; b < ir_nblocks; b++)
    for (IrInst *in = ir_blocks[b]->reachable ? ir_blocks[b]->first : NULL; in; in = in->next) {
      IrInst *v = in->c;
      if (!v || !ir_index_use(in, v) || m[v->id] != 1 || v->fp)
        continue;
      // sxtw を出すもの: 4 バイトへの符号つきの拡張と、w レジスタで計算して広げる int の計算
      if ((v->op == IR_EXT && v->size == 4 && v->sign) || (ir_is_nsw32(v) && ir_nsw_w(v)))
        m[v->id] = 4, v->low32 = true;
    }
  for (int b = 0; b < ir_nblocks; b++)
    for (IrInst *in = ir_blocks[b]->reachable ? ir_blocks[b]->first : NULL; in; in = in->next)
      if (in->c && ir_index_use(in, in->c) && m[in->c->id] == 4)
        in->w32 = true;
}

// 広げなくてよくなった 4 バイトへの拡張（ir_mark_low32）は、ただの写し。元の値をそのまま使う（2026-12-27）。ただし、元の値に
// low32 の印がなく、使う計算が入力の印を見て w の形になるもの（ir_nsw_w。結果は広げて使う int の計算）なら残す
void ir_drop_ext32(void) {
  for (int b = 0; b < ir_nblocks; b++)
    if (ir_blocks[b]->reachable)
      for (IrInst *in = ir_blocks[b]->first; in; in = in->next)
        if (ir_is_nsw32(in) && !in->low32) {
          if (in->a->op == IR_EXT)
            in->a->copy_kept = true;
          if (in->b->op == IR_EXT)
            in->b->copy_kept = true;
        }
  for (int b = 0; b < ir_nblocks; b++)
    if (ir_blocks[b]->reachable)
      for (IrInst *in = ir_blocks[b]->first; in; in = in->next)
        if (in->op == IR_EXT && in->size == 4 && in->low32 && (!in->copy_kept || (in->a->low32 && in->a->op != IR_EXT))) {
          in->repl = in->a;
          ir_repl_pending = true;
        }
  if (ir_repl_pending)
    ir_fixup();
}

// ロード・ストアのアドレスを、アドレッシングモードに畳み込む:
//   [x29 + ofs]（メモリに置いた局所変数）、[base + imm]、[base + idx]、[base + idx << log2(size)]
void ir_fold_addresses(void) {
  for (int b = 0; b < ir_nblocks; b++) {
    IrBlock *bb = ir_blocks[b];
    if (!bb->reachable)
      continue;
    for (IrInst *in = bb->first; in; in = in->next) {
      if ((in->op != IR_LOAD && in->op != IR_STORE) || in->acq)
        continue;
      IrInst *addr = in->a;
      if (addr->op == IR_LADDR) {
        in->a = NULL;
        in->fp_base = true;
        in->imm = addr->imm;
        continue;
      }
      if (addr->op != IR_ADD)
        continue;
      IrInst *base = addr->a, *idx = addr->b;
      if (idx->op == IR_CONST && ir_addr_ofs_ok(idx->imm, in->size)) {
        if (base->op == IR_LADDR) {
          in->a = NULL;
          in->fp_base = true;
          in->imm = base->imm + idx->imm;
        } else {
          in->a = base;
          in->imm = idx->imm;
        }
        continue;
      }
      if (idx->op == IR_CONST || !IR_HAS_INDEX)
        continue;
      if (idx->op == IR_LADDR && base->op != IR_LADDR) {
        IrInst *t = base;     // 局所変数の番地を土台に
        base = idx;
        idx = t;
      }
      // 局所変数の配列の b[i] も [番地, i] に（番地はレジスタに作る。ループの外に出せる。2026-11-27。
      // 前は add で番地を作ってから [x] で読み書きしていた）
      in->a = base;
      in->c = idx;
      in->shift = 0;
      int k = ir_log2(in->size);
      if (idx->op == IR_SHL && idx->b->op == IR_CONST && idx->b->imm == k && k > 0) {
        in->c = idx->a;
        in->shift = k;
      }
    }
  }
}

// 大域変数の番地を、同じオフセットの読み書きの土台にだけ使うなら、ページだけをレジスタに置き、残りは読み書きの命令に
// 書く（adrp x, sym; ldr w, [x, :lo12:sym]。2026-12-27。前はどれも adrp・add・ldr の 3 命令だった）。
// 並びを決めた後、レジスタを割り当てる前に。uses は数えてあること
static int ir_lo12_size(IrInst *in) {
  return in->op == IR_LOAD && in->fp ? in->fsz : in->op == IR_STORE && in->b->fp ? in->b->fsz : in->size;
}

// a を土台に、1 命令の :lo12: で書ける読み書きか
static bool ir_lo12_ok(IrInst *in) {
  IrInst *a = in->a;
  if ((in->op != IR_LOAD && in->op != IR_STORE) || in->acq || in->fp_base || in->c || !a || a->op != IR_GADDR || in->b == a)
    return false;
  int size = ir_lo12_size(in);
  return use_direct(a->sym) && in->imm >= 0 && in->imm % size == 0 && get_align(a->sym) % size == 0;
}

void ir_fold_lo12(void) {
  int n = 0;
  for (int i = 0; i < ir_norder; i++)
    for (IrInst *in = ir_order[i]->first; in; in = in->next)
      if (in->op == IR_GADDR) {
        in->visit = 0;          // 土台に使う読み書きの数
        n++;
      }
  if (!n)
    return;
  for (int i = 0; i < ir_norder; i++)
    for (IrInst *in = ir_order[i]->first; in; in = in->next)
      if (ir_lo12_ok(in) && (!in->a->visit || in->a->imm == in->imm)) {
        in->a->imm = in->imm;
        in->a->visit++;
      }
  for (int i = 0; i < ir_norder; i++)
    for (IrInst *in = ir_order[i]->first; in; in = in->next)
      if (ir_lo12_ok(in) && in->a->visit == in->a->uses)
        in->page = in->a->page = true;
}

// bb を pred から来る辺を除く（phi の引数も一緒に）
void ir_remove_edge(IrBlock *pred, IrBlock *bb) {
  int k = -1;
  for (int i = 0; i < bb->npreds; i++)
    if (bb->preds[i] == pred)
      k = i;
  if (k < 0)
    return;
  for (IrInst *in = bb->first; in; in = in->next)
    if (in->op == IR_PHI && in->nargs == bb->npreds) {
      memmove(in->args + k, in->args + k + 1, sizeof(IrInst *) * (in->nargs - k - 1));
      in->nargs--;
    }
  memmove(bb->preds + k, bb->preds + k + 1, sizeof(IrBlock *) * (bb->npreds - k - 1));
  bb->npreds--;
}

// 条件が定数の分岐を、まっすぐな分岐にする。通らなくなったブロックを除く（インライン展開の後に多い）
bool ir_fold_branches(void) {
  bool changed = false;
  for (int b = 0; b < ir_nblocks; b++) {
    IrBlock *bb = ir_blocks[b];
    IrInst *br = bb->last;
    if (!bb->reachable || !br || br->op != IR_CBR || br->a->op != IR_CONST)
      continue;
    IrBlock *taken = br->a->imm ? bb->succ[0] : bb->succ[1];
    IrBlock *other = br->a->imm ? bb->succ[1] : bb->succ[0];
    if (taken != other)
      ir_remove_edge(bb, other);
    br->op = IR_BR;
    br->a = NULL;
    bb->succ[0] = taken;
    bb->nsucc = 1;
    changed = true;
  }
  if (!changed)
    return false;
  // 到達できなくなったブロックを除く
  for (int b = 0; b < ir_nblocks; b++)
    ir_blocks[b]->reachable = false;
  ir_mark_reachable(ir_blocks[0]);
  for (int b = 0; b < ir_nblocks; b++) {
    IrBlock *bb = ir_blocks[b];
    if (bb->reachable)
      continue;
    for (int i = 0; i < bb->nsucc; i++)
      if (bb->succ[i]->reachable)
        ir_remove_edge(bb, bb->succ[i]);
  }
  return true;
}
