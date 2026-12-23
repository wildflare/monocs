// 中間表現: 片付け、定数の畳み込みと簡約

#include "ir_int.h"

//
// 片付け: 到達しないブロックを除き、自明な phi を置き換える
//

void ir_remove(IrInst *in) {
  IrBlock *bb = in->bb;
  if (in->prev)
    in->prev->next = in->next;
  else
    bb->first = in->next;
  if (in->next)
    in->next->prev = in->prev;
  else
    bb->last = in->prev;
}

// まっすぐ続くブロック（前任が 1 つだけで、その前任の行き先も 1 つだけ）を、前任につなぐ（2026-12-23）。関数をその場に展開した
// 続き・ループの本体の後ろ（continue の行き先）などが細かく分かれたままで、ブロックの中だけを見る段（命令の並べ替え・
// 番地のまとめなど）が、短い並びごとにしか働いていなかった。つないだら true（支配木は作り直す）
bool ir_merge_blocks(void) {
  bool any = false;
  for (int b = 0; b < ir_nblocks; b++) {
    IrBlock *bb = ir_blocks[b];
    while (bb->reachable && bb->last && bb->last->op == IR_BR) {
      IrBlock *s = bb->succ[0];
      if (s == bb || s == ir_blocks[0] || s->npreds != 1 || s->jmp_id || !s->first || s->first->op == IR_PHI)
        break;
      ir_remove(bb->last);
      for (IrInst *in = s->first; in; in = in->next)
        in->bb = bb;
      s->first->prev = bb->last;
      if (bb->last)
        bb->last->next = s->first;
      else
        bb->first = s->first;
      bb->last = s->last;
      bb->nsucc = s->nsucc;
      if (s->succ == s->succ_buf) {
        bb->succ = bb->succ_buf;
        memcpy(bb->succ_buf, s->succ_buf, sizeof s->succ_buf);
        bb->capsucc = s->capsucc;
      } else {
        bb->succ = s->succ;
        bb->capsucc = s->capsucc;
      }
      for (int k = 0; k < bb->nsucc; k++) {
        IrBlock *t = bb->succ[k];
        for (int p = 0; p < t->npreds; p++)
          if (t->preds[p] == s)
            t->preds[p] = bb;
      }
      s->reachable = false;
      s->first = s->last = NULL;
      s->npreds = s->nsucc = 0;
      any = true;
    }
  }
  return any;
}

void ir_cleanup(void) {
  ir_mark_reachable(ir_blocks[0]);
  // 到達しない前任を、phi の引数と一緒に除く
  for (int b = 0; b < ir_nblocks; b++) {
    IrBlock *bb = ir_blocks[b];
    if (!bb->reachable)
      continue;
    int k = 0;
    for (int i = 0; i < bb->npreds; i++) {
      if (!bb->preds[i]->reachable)
        continue;
      // phi はブロックの頭に並ぶ（作るのは ir_new_phi の ir_prepend だけ）ので、phi でない命令で止める（2026-11-27。
      // 前はブロックの命令を毎回最後までたどり、Pi 5 で ir_cleanup が全体の 3%）
      for (IrInst *in = bb->first; in && in->op == IR_PHI; in = in->next)
        if (in->nargs == bb->npreds)
          in->args[k] = in->args[i];
      bb->preds[k++] = bb->preds[i];
    }
    for (IrInst *in = bb->first; in && in->op == IR_PHI; in = in->next)
      if (in->nargs == bb->npreds)
        in->nargs = k;
    bb->npreds = k;
  }
  // 自明な phi（引数がすべて同じか自分自身）を置き換える。変わらなくなるまで
  for (bool changed = true; changed;) {
    changed = false;
    for (int b = 0; b < ir_nblocks; b++) {
      IrBlock *bb = ir_blocks[b];
      if (!bb->reachable)
        continue;
      for (IrInst *in = bb->first; in && in->op == IR_PHI; in = in->next) {
        if (in->repl)
          continue;
        ir_resolve_operands(in);
        IrInst *same = NULL;
        bool trivial = true;
        for (int i = 0; i < in->nargs; i++) {
          IrInst *op = in->args[i];
          if (op == same || op == in)
            continue;
          if (same) {
            trivial = false;
            break;
          }
          same = op;
        }
        if (trivial && same) {
          in->repl = same;
          ir_repl_pending = true;
          changed = true;
        }
      }
    }
  }
  ir_repl_pending = false;
  for (int b = 0; b < ir_nblocks; b++) {
    IrBlock *bb = ir_blocks[b];
    if (!bb->reachable)
      continue;
    for (IrInst *in = bb->first, *next; in; in = next) {
      next = in->next;
      if (in->repl) {
        ir_remove(in);
        continue;
      }
      ir_resolve_operands(in);
    }
  }
}

// 使われる回数
void ir_count_uses(void) {
  for (int b = 0; b < ir_nblocks; b++)
    for (IrInst *in = ir_blocks[b]->first; in; in = in->next)
      in->uses = 0;
  for (int b = 0; b < ir_nblocks; b++) {
    if (!ir_blocks[b]->reachable)
      continue;
    for (IrInst *in = ir_blocks[b]->first; in; in = in->next) {
      if (in->a)
        in->a->uses++;
      if (in->b && in->op != IR_COPY) // コピーの b は書き込む先
        in->b->uses++;
      if (in->c)
        in->c->uses++;
      for (int i = 0; i < in->nargs; i++)
        in->args[i]->uses++;
    }
  }
}

//
// 最適化（SSA の上で）: 定数の畳み込みと簡約、不要な拡張の除去、共通部分式の除去、不要なコードの除去
//
TLS static int ir_visit_stamp;

static bool ir_is_const_val(IrInst *v, int64_t c) {
  return v && v->op == IR_CONST && v->imm == c;
}

static int64_t ir_ext_val(int64_t v, int size, bool sign) {
  switch (size) {
  case 1: return sign ? (int64_t)(int8_t)v : (int64_t)(uint8_t)v;
  case 2: return sign ? (int64_t)(int16_t)v : (int64_t)(uint16_t)v;
  case 4: return sign ? (int64_t)(int32_t)v : (int64_t)(uint32_t)v;
  }
  return v;
}

// 値 v が、下位 bits ビットを符号拡張（sign）またはゼロ拡張（!sign）した形か
static bool ir_known_fits(int b, bool s, int bits, bool sign) {
  if (sign)
    return (s && b <= bits) || (!s && b < bits);
  return !s && b <= bits;
}

// 結果を覚えないので、1 回の問い合わせで調べる数に上限を設ける（false は常に安全な答え）
TLS static int ir_fits_steps;

static bool ir_fits_r(IrInst *v, int bits, bool sign, int depth) {
  if (bits >= 64)
    return true;
  if (depth > 16 || ++ir_fits_steps > 256)
    return false;
  if (v->nsw)
    return ir_known_fits(32, true, bits, sign);
  if (v->wform)
    return ir_known_fits(32, false, bits, sign);
  // b をずらす・反転する形にまとめた後（ir_fold_shifted）は、b の幅では決められない。AND なら a より大きくならない
  if ((v->op == IR_AND || v->op == IR_OR || v->op == IR_XOR) && (v->bshift || v->bnot))
    return v->op == IR_AND && ir_fits_r(v->a, sign ? bits - 1 : bits, false, depth + 1);
  switch (v->op) {
  case IR_CONST:
    if (sign)
      return v->imm >= -(1LL << (bits - 1)) && v->imm < (1LL << (bits - 1));
    return (uint64_t)v->imm < (1ULL << bits);
  case IR_EXT:
    return ir_known_fits(v->size * 8, v->sign, bits, sign);
  case IR_LOAD:
  case IR_CALL:
  case IR_XCHG:
    return v->size > 0 && v->size < 8 && ir_known_fits(v->size * 8, v->sign, bits, sign);
  case IR_BSWAP:     // size の幅でゼロ拡張された値
    return v->size < 8 && ir_known_fits(v->size * 8, false, bits, sign);
  case IR_CAS:
  case IR_CMP:
  case IR_FCMP:
  case IR_BOOL:
    return ir_known_fits(1, false, bits, sign);
  case IR_AND: {
    // どちらかがゼロ拡張された狭い値なら、結果も同じ幅に収まる（符号つきなら 1 ビット狭く）
    int b = sign ? bits - 1 : bits;
    if (ir_fits_r(v->a, b, false, depth + 1) || ir_fits_r(v->b, b, false, depth + 1))
      return true;
    return ir_fits_r(v->a, bits, sign, depth + 1) && ir_fits_r(v->b, bits, sign, depth + 1);
  }
  case IR_OR:
  case IR_XOR:
    // 両方が同じように拡張された値なら、ビットごとの演算の結果も同じ
    return ir_fits_r(v->a, bits, sign, depth + 1) && ir_fits_r(v->b, bits, sign, depth + 1);
  case IR_SHL:       // 定数だけずらしても幅に収まる（p[0] << 16 など。2026-12-22）
    return v->b->op == IR_CONST && v->b->imm >= 0 && v->b->imm < bits - 1 &&
           ir_fits_r(v->a, bits - (int)v->b->imm, sign, depth + 1);
  case IR_SHR: {
    // 論理右シフト: 定数だけずらせば、上からその数だけは 0
    int n = v->b->op == IR_CONST && v->b->imm > 0 && v->b->imm < 64 ? (int)v->b->imm : 0;
    int b = sign ? bits - 1 : bits;
    if (b < 1)
      return false;
    return b >= 64 - n || ir_fits_r(v->a, b + n, false, depth + 1);
  }
  case IR_UDIV:      // 商は割られる数より、余りは割られる数・割る数より大きくならない
    return ir_fits_r(v->a, sign ? bits - 1 : bits, false, depth + 1);
  case IR_UREM:
    return ir_fits_r(v->a, sign ? bits - 1 : bits, false, depth + 1) ||
           ir_fits_r(v->b, sign ? bits - 1 : bits, false, depth + 1);
  case IR_SAR:
    // 符号拡張された値の算術右シフト
    return sign && ir_fits_r(v->a, bits, true, depth + 1);
  case IR_SELECT:
    if (v->bshift)      // 片方に計算が入っている（wform は上で見た）
      return false;
    return !v->fp && ir_fits_r(ir_resolve(v->b), bits, sign, depth + 1) &&
           ir_fits_r(ir_resolve(v->c), bits, sign, depth + 1);
  case IR_PHI: {
    // 調べている途中の phi に戻ってきたら、満たすと仮定する（輪の外の定義が満たせば、帰納法で輪の中も満たす）。
    // 調べ終わったら印を消す（別の幅・符号で、または仮定なしで調べ直すことがあるので、結果を残さない）
    // 仮定は同じ幅・符号の問い合わせにだけ使う
    int key = bits * 2 + sign;
    if (v->visit == ir_visit_stamp)
      return v->fits_key == key;
    v->visit = ir_visit_stamp;
    v->fits_key = key;
    bool ok = true;
    for (int i = 0; i < v->nargs && ok; i++)
      ok = ir_fits_r(ir_resolve(v->args[i]), bits, sign, depth + 1);
    v->visit = 0;
    return ok;
  }
  default:
    return false;
  }
}

bool ir_fits(IrInst *v, int bits, bool sign) {
  ir_visit_stamp++;
  ir_fits_steps = 0;
  return ir_fits_r(v, bits, sign, 0);
}

static bool ir_commutative(IrOp op) {
  return op == IR_ADD || op == IR_MUL || op == IR_AND || op == IR_OR || op == IR_XOR;
}

int ir_log2(int64_t v) {
  if (v <= 0 || (v & (v - 1)))
    return -1;
  int k = 0;
  while ((1LL << k) != v)
    k++;
  return k;
}

static bool ir_fold(IrOp op, int64_t a, int64_t b, int cond, int64_t *r) {
  uint64_t ua = a, ub = b;
  switch (op) {
  case IR_ADD: *r = (int64_t)(ua + ub); return true;
  case IR_SUB: *r = (int64_t)(ua - ub); return true;
  case IR_MUL: *r = (int64_t)(ua * ub); return true;
  case IR_SDIV: if (!b || (a == INT64_MIN && b == -1)) return false; *r = a / b; return true;
  case IR_UDIV: if (!b) return false; *r = (int64_t)(ua / ub); return true;
  case IR_SREM: if (!b || (a == INT64_MIN && b == -1)) return false; *r = a % b; return true;
  case IR_UREM: if (!b) return false; *r = (int64_t)(ua % ub); return true;
  case IR_AND: *r = a & b; return true;
  case IR_OR: *r = a | b; return true;
  case IR_XOR: *r = a ^ b; return true;
  case IR_SHL: if (ub > 63) return false; *r = (int64_t)(ua << ub); return true;
  case IR_SHR: if (ub > 63) return false; *r = (int64_t)(ua >> ub); return true;
  case IR_SAR: if (ub > 63) return false; *r = a >> ub; return true;
  case IR_CMP:
    switch (cond) {
    case CC_EQ: *r = a == b; return true;
    case CC_NE: *r = a != b; return true;
    case CC_LT: *r = a < b; return true;
    case CC_LE: *r = a <= b; return true;
    case CC_GT: *r = a > b; return true;
    case CC_GE: *r = a >= b; return true;
    case CC_LO: *r = ua < ub; return true;
    case CC_LS: *r = ua <= ub; return true;
    case CC_HI: *r = ua > ub; return true;
    case CC_HS: *r = ua >= ub; return true;
    }
    return false;
  default:
    return false;
  }
}

static const int ir_swap_cond[] = {CC_EQ, CC_NE, CC_GT, CC_GE, CC_LT, CC_LE, CC_HI, CC_HS, CC_LO, CC_LS};

static IrInst *ir_simplify_i2f(IrInst *in) {
  IrInst *a = in->a;
  // 整数の定数の変換は、正確に表せるとき（double は 2^53、float は 2^24 まで）だけ畳む（丸めがないので、丸めモードに
  // よらない。2026-12-11。前は 2.0 * x の 2 を毎回 scvtf で作っていた）
  if (a->op == IR_CONST) {
    uint64_t lim = in->fsz == 8 ? 1ULL << 53 : 1ULL << 24;
    bool neg = in->sign && a->imm < 0;
    uint64_t mag = neg ? -(uint64_t)a->imm : (uint64_t)a->imm;
    if (mag <= lim) {
      IrInst *k = ir_new(IR_FCONST);
      k->fp = true;
      k->fsz = in->fsz;
      if (in->fsz == 8) {
        double d = neg ? -(double)mag : (double)mag;
        memcpy(&k->imm, &d, 8);
      } else {
        float f = neg ? -(float)mag : (float)mag;
        uint32_t u;
        memcpy(&u, &f, 4);
        k->imm = u;
      }
      ir_insert_before(in, k);
      return k;
    }
  }
  return NULL;
}

// 1.0 を掛ける計算と、float の定数どうしの積で、正確に表せるもの（2026-12-23。展開した関数に渡した定数など）。丸めがないので、
// 丸めモードにも例外の印にもよらない
static IrInst *ir_simplify_fmul(IrInst *in) {
  IrInst *a = in->a, *b = in->b;
  if (in->fsz != 4 && in->fsz != 8)
    return NULL;
  int64_t one = in->fsz == 8 ? 0x3ff0000000000000 : 0x3f800000;
  if (a->op == IR_FCONST && b->op == IR_FCONST && in->fsz == 4) {
    float x, y;
    uint32_t u = (uint32_t)a->imm, v = (uint32_t)b->imm;
    memcpy(&x, &u, 4);
    memcpy(&y, &v, 4);
    double p = (double)x * (double)y;     // 24 ビットどうしの積は double で正確
    double m = p < 0 ? -p : p;
    if (m >= 0x1p-100 && m <= 0x1p100 && (double)(float)p == p) {
      float f = (float)p;
      memcpy(&u, &f, 4);
      IrInst *k = ir_new(IR_FCONST);
      k->fp = true;
      k->fsz = 4;
      k->imm = u;
      ir_insert_before(in, k);
      return k;
    }
  }
  // 相手が積なら、ほかの式の積と積和にまとめる形になりうるので、そのまま
  if (b->op == IR_FCONST && b->imm == one && a->op != IR_FMUL)
    return a;
  if (a->op == IR_FCONST && a->imm == one && b->op != IR_FMUL)
    return b;
  return NULL;
}

// 右が定数の二項演算
static IrInst *ir_simplify_const(IrInst *in) {
  IrInst *a = in->a, *b = in->b;
  int64_t c = b->imm;
  // (x ± c1) ± c2 → x + (±c1 ± c2)（後置の増減 x++ は (x += 1) - 1 の形で来る。2026-11-27）。同じ形
  // （w の命令か・符号つきのあふれなしか）のときだけ
  if ((in->op == IR_ADD || in->op == IR_SUB) && (a->op == IR_ADD || a->op == IR_SUB) && a->b &&
      a->b->op == IR_CONST && !a->fp && a->wform == in->wform && a->nsw == in->nsw) {
    uint64_t t = (in->op == IR_ADD ? (uint64_t)c : 0 - (uint64_t)c) +
                 (a->op == IR_ADD ? (uint64_t)a->b->imm : 0 - (uint64_t)a->b->imm);
    if (in->wform)
      t = (uint32_t)t;
    if (t == 0)
      return a->a;
    in->op = IR_ADD;
    in->a = a->a;
    in->b = ir_const_before(in, (int64_t)t);
    return NULL;
  }
  switch (in->op) {
  case IR_ADD:
  case IR_SUB:
  case IR_OR:
  case IR_XOR:
  case IR_SHL:
  case IR_SHR:
  case IR_SAR:
    if (c == 0)
      return a;
    return NULL;
  case IR_MUL:
    if (c == 1)
      return a;
    if (c == 0)
      return b;
    if (ir_log2(c) > 0) {
      in->op = IR_SHL;
      in->b = ir_const_before(in, ir_log2(c));
    }
    return NULL;
  case IR_UDIV:
    if (c == 1)
      return a;
    if (ir_log2(c) > 0) {
      in->op = IR_SHR;
      in->b = ir_const_before(in, ir_log2(c));
    }
    return NULL;
  case IR_SDIV:
    if (c == 1)
      return a;
    return NULL;
  case IR_AND:
    if (c == -1)
      return a;
    if (c == 0)
      return b;
    return NULL;
  default:
    return NULL;
  }
}

// (x >> n) | (x << (幅 - n)) を ror に（2026-12-22。| は ^・+ でもよい。重なるビットがない）
bool ir_match_ror(IrInst *in) {
  if (in->op != IR_OR && in->op != IR_XOR && in->op != IR_ADD)
    return false;
  IrInst *r = in->a->op == IR_SHR ? in->a : in->b, *l = r == in->a ? in->b : in->a;
  if (r->op != IR_SHR || l->op != IR_SHL || r->bshift || l->bshift || r->a != l->a || r->b->op != IR_CONST || l->b->op != IR_CONST)
    return false;
  int64_t n = r->b->imm, w = l->wform ? 32 : 64;
  if (n <= 0 || n >= w || l->b->imm != w - n || l->nsw || in->nsw || (w == 32 && !ir_fits(r->a, 32, false)))
    return false;
  in->op = IR_ROR;
  in->wform = w == 32;
  in->a = r->a;
  in->b = r->b;
  return true;
}

// x が 0 かどうかだけを見るとき: 符号つきの x % 2^k は x & (2^k - 1) でよい（2026-12-22）
static IrInst *ir_simplify_test(IrInst *in, IrInst *x) {
  if (x->op != IR_SREM || x->b->op != IR_CONST)
    return x;
  uint64_t c = x->b->imm < 0 ? 0 - (uint64_t)x->b->imm : (uint64_t)x->b->imm;
  if (!c || (c & (c - 1)))
    return x;
  IrInst *m = ir_new(IR_AND);
  m->a = x->a;
  m->b = ir_const_before(in, (int64_t)(c - 1));
  ir_insert_before(in, m);
  return m;
}

// 二項演算と比較
static IrInst *ir_simplify_bin(IrInst *in) {
  if (ir_match_ror(in))
    return NULL;
  IrInst *a = in->a, *b = in->b;
  if (a->op == IR_CONST && b->op != IR_CONST && (ir_commutative(in->op) || in->op == IR_CMP)) {
    in->a = b;
    in->b = a;
    if (in->op == IR_CMP)
      in->cond = ir_swap_cond[in->cond];
    a = in->a;
    b = in->b;
  }
  int64_t r;
  if (a->op == IR_CONST && b->op == IR_CONST && ir_fold(in->op, a->imm, b->imm, in->cond, &r)) {
    if (in->wform)
      r = (int64_t)(uint32_t)r;
    else if (in->nsw)
      r = (int64_t)(int32_t)r;
    return ir_const_before(in, r);
  }
  if (b->op != IR_CONST) {
    if (a == b && (in->op == IR_SUB || in->op == IR_XOR))
      return ir_const_before(in, 0);
    return NULL;
  }
  if (in->op == IR_CMP && b->imm == 0 && (in->cond == CC_EQ || in->cond == CC_NE))
    in->a = ir_simplify_test(in, a);
  return ir_simplify_const(in);
}

// すべて同じ値の phi はその値
static IrInst *ir_simplify_phi(IrInst *in) {
  IrInst *same = NULL;
  for (int i = 0; i < in->nargs; i++) {
    IrInst *op = in->args[i];
    if (op == same || op == in)
      continue;
    if (same)
      return NULL;
    same = op;
  }
  return same;
}

// 条件分岐: 0 との比較・真偽値への変換をはずす（cbz・cbnz にできる）
static IrInst *ir_simplify_cbr(IrInst *in) {
  IrInst *a = in->a = ir_simplify_test(in, in->a);
  if (a->op == IR_BOOL) {
    in->a = a->a;
    return NULL;
  }
  if (a->op == IR_CMP && ir_is_const_val(a->b, 0) && (a->cond == CC_NE || a->cond == CC_EQ)) {
    in->a = a->a;
    if (a->cond == CC_EQ) {
      IrBlock *t = in->bb->succ[0];
      in->bb->succ[0] = in->bb->succ[1];
      in->bb->succ[1] = t;
    }
    return NULL;
  }
  return NULL;
}

// 1 つの命令を簡単にする。同じ値になる命令（置き換え先）を返すか、命令を書き換えて NULL を返す
static IrInst *ir_simplify(IrInst *in) {
  IrInst *a = in->a, *b = in->b;
  switch (in->op) {
  case IR_STORE:
    // size バイトの書き込みは下位 size バイトしか書かないので、値が size バイト以上への拡張なら、拡張の前の値を
    // 書く（strb の前の uxtb など。2026-11-27）
    while (b && !b->fp && in->size < 8 && b->op == IR_EXT && b->size >= in->size && !b->a->fp) {
      in->b = b = b->a;
    }
    return NULL;
  case IR_EXT:
    if (a->op == IR_CONST)
      return ir_const_before(in, ir_ext_val(a->imm, in->size, in->sign));
    if (ir_fits(a, in->size * 8, in->sign))
      return a;
    if (a->op == IR_EXT && a->size >= in->size) {
      in->a = a->a; // 外側の方が狭い: 内側の拡張は要らない
      return NULL;
    }
    return NULL;
  case IR_I2F:
    return ir_simplify_i2f(in);
  case IR_BOOL:
    a = in->a = ir_simplify_test(in, a);
    if (a->op == IR_CONST)
      return ir_const_before(in, a->imm != 0);
    if (ir_fits(a, 1, false))
      return a;
    return NULL;
  case IR_BSWAP:
    if (a->op == IR_CONST) {
      uint64_t u = a->imm, r = 0;
      for (int i = 0; i < in->size; i++)
        r = (r << 8) | ((u >> (8 * i)) & 0xff);
      return ir_const_before(in, (int64_t)r);
    }
    return NULL;
  case IR_NEG:
  case IR_NOT:
    if (a->op == IR_CONST) {
      int64_t r = in->op == IR_NEG ? (int64_t)(0 - (uint64_t)a->imm) : ~a->imm;
      if (in->wform)
        r = (int64_t)(uint32_t)r;
      else if (in->nsw)
        r = (int64_t)(int32_t)r;
      return ir_const_before(in, r);
    }
    return NULL;
  case IR_ADD: case IR_SUB: case IR_MUL: case IR_SDIV: case IR_UDIV: case IR_SREM: case IR_UREM:
  case IR_AND: case IR_OR: case IR_XOR: case IR_SHL: case IR_SHR: case IR_SAR: case IR_CMP:
    return ir_simplify_bin(in);
  case IR_FMUL:
    return ir_simplify_fmul(in);
  case IR_PHI:
    return ir_simplify_phi(in);
  case IR_CBR:
    return ir_simplify_cbr(in);
  default:
    return NULL;
  }
}

// 置き換えた値をたどり、置き換えた命令を除く
void ir_fixup(void) {
  ir_repl_pending = false;
  for (int b = 0; b < ir_nblocks; b++) {
    IrBlock *bb = ir_blocks[b];
    if (!bb->reachable)
      continue;
    for (IrInst *in = bb->first, *next; in; in = next) {
      next = in->next;
      if (in->repl) {
        ir_remove(in);
        continue;
      }
      ir_resolve_operands(in);
    }
  }
}

void ir_simplify_all(void) {
  for (int b = 0; b < ir_nblocks; b++) {
    IrBlock *bb = ir_blocks[b];
    if (!bb->reachable)
      continue;
    for (IrInst *in = bb->first; in; in = in->next) {
      if (in->repl)
        continue;
      if (ir_repl_pending)
        ir_resolve_operands(in);   // 置き換えがまだなければ、どの入力もたどる先がない（2026-11-27）
      IrInst *r = ir_simplify(in);
      if (r && r != in) {
        in->repl = r;
        ir_repl_pending = true;
      }
    }
  }
  if (ir_repl_pending)
    ir_fixup();
}

// 支配木（Cooper, Harvey, Kennedy, "A Simple, Fast Dominance Algorithm"）
TLS IrBlock **ir_rpo;
TLS int ir_nrpo;
