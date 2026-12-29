// 中間表現: SSA を抜ける

#include "ir_int.h"

// SSA を抜けるときに分けた辺のブロック（写しと分岐だけ）を、前任の条件分岐の前に寄せる（2026-12-11）: 前任が
// 比べの結果（フラグ）で分岐し、写しの書く先のレジスタがもう一方の後続（ループの出口など）の入口で生きている値に
// 使われていなければ、写しを分岐の前で動かしても、もう一方の道では誰も読まない。分岐はブロックの先へ直接飛び、
// ブロックは届かなくなって出さない（ループの戻りが「b.cond で抜ける → mov → b で戻る」から「mov → b.cond で
// 戻る」になる）。ループの戻りの辺（行き先が前任を支配する）だけ。レジスタの割り当ての後なので、割り当ては変わらない
#define IR_HOIST_COPIES_MAX 8

//
// SSA を抜ける: phi を、前任の最後のコピーにする
//
static IrInst *ir_copy_to(IrInst *dst, IrInst *src) {
  IrInst *in = ir_new(IR_COPY);
  in->a = src;
  in->b = dst; // b は書き込む先（コピーは自分の値を作らない）
  return in;
}

// p の指す先から次の番地を読んで進むループで、前の p も持ち越すもの（リストを逆順にするなど）は、前の p を写しに移す（2026-12-23）:
//   頭: q = [p]; … p を使う; r = p; p = q   →   頭: t = p; q = [p]; … t を使う; r = t
// 読んだ q を p と同じレジスタに受けられ、次の読み出しがすぐ始まる（前は p = q の mov を待っていた）。mov の数は同じ
static void ir_split_chase(void) {
  for (int b = 0; b < ir_nblocks; b++) {
    IrBlock *H = ir_blocks[b];
    if (!H->reachable || H->npreds != 2)
      continue;
    for (IrInst *p = H->first; p && p->op == IR_PHI; p = p->next) {
      if (p->fp || p->nargs != 2)
        continue;
      for (int k = 0; k < 2; k++) {
        IrInst *q = p->args[k];
        if (q->op != IR_LOAD || q->bb != H || q->a != p || q->c || q->size != 8 || q->vol || H->preds[k] != H)
          continue;
        bool carried = false;     // ほかの頭の phi に渡す
        for (IrInst *o = H->first; o && o->op == IR_PHI; o = o->next)
          carried |= o != p && o->args[k] == p;
        if (!carried)
          continue;
        IrInst *at = H->first;
        while (at->op == IR_PHI)
          at = at->next;
        IrInst *t = ir_new(IR_ADD);     // t = p（命令は add t, p, #0）
        t->a = p;
        t->b = ir_const_before(at, 0);
        ir_insert_before(at, t);
        for (int i = 0; i < ir_nblocks; i++)
          for (IrInst *in = ir_blocks[i]->reachable ? ir_blocks[i]->first : NULL; in; in = in->next) {
            if (in == t || in == q)
              continue;
            if (in->a == p) in->a = t;
            if (in->b == p) in->b = t;
            if (in->c == p) in->c = t;
            for (int m = 0; m < in->nargs; m++)
              if (in->args[m] == p && !(in->op == IR_PHI && in->bb == H && in->bb->preds[m] != H))
                in->args[m] = t;
          }
        break;
      }
    }
  }
}

void ir_out_of_ssa(void) {
  ir_split_chase();
  int nblocks = ir_nblocks;
  for (int b = 0; b < nblocks; b++) {
    IrBlock *bb = ir_blocks[b];
    if (!bb->reachable || !bb->first || bb->first->op != IR_PHI)
      continue;
    for (int k = 0; k < bb->npreds; k++) {
      IrBlock *pred = bb->preds[k];
      // 重要な辺（前任が分岐する）は、間にブロックを入れる
      if (pred->last->op == IR_INDBR || pred->last->op == IR_SWTAB)
        ir_unsupported();   // 番地で飛ぶので間に入れられない（入口のブロックは前任が 1 つなので来ないはず）
      if (pred->nsucc > 1) {
        IrBlock *mid = ir_new_block();
        mid->reachable = true;
        for (int i = 0; i < pred->nsucc; i++)
          if (pred->succ[i] == bb)
            pred->succ[i] = mid;
        IrInst *br = ir_new(IR_BR);
        ir_append(mid, br);
        mid->succ[0] = bb;
        mid->nsucc = 1;
        ir_add_pred(mid, pred);
        bb->preds[k] = mid;
        pred = mid;
      }
      // 並列コピー（すべての phi に同時に代入する）を、順番のあるコピーに並べる。
      // ほかのコピーの元になっている phi には、そのコピーが終わるまで書かない。輪になったら一時的な値に移す
      IrInst *term = pred->last;
      IrInst *dst[256], *src[256];
      int n = 0;
      for (IrInst *phi = bb->first; phi && phi->op == IR_PHI; phi = phi->next) {
        if (phi->args[k] == phi)
          continue;
        if (n == 256)
          ir_unsupported();
        dst[n] = phi;
        src[n] = phi->args[k];
        n++;
      }
      bool done[256] = {0};
      for (int left = n; left > 0;) {
        bool progress = false;
        for (int i = 0; i < n; i++) {
          if (done[i])
            continue;
          bool blocked = false;
          for (int j = 0; j < n && !blocked; j++)
            if (!done[j] && j != i && src[j] == dst[i])
              blocked = true;
          if (blocked)
            continue;
          ir_insert_before(term, ir_copy_to(dst[i], src[i]));
          if (!dst[i]->hint)
            dst[i]->hint = src[i];
          if (!src[i]->hint)
            src[i]->hint = dst[i];
          done[i] = true;
          left--;
          progress = true;
        }
        if (!progress) {
          int i = 0;
          while (done[i])
            i++;
          IrInst *t = ir_new(IR_COPY);
          t->a = dst[i];
          t->fp = dst[i]->fp;       // 小数の入れ替え（2026-12-29。前は整数の扱いになり、アセンブラの誤りになった）
          t->fsz = dst[i]->fsz;
          ir_insert_before(term, t);
          for (int j = 0; j < n; j++)
            if (!done[j] && src[j] == dst[i])
              src[j] = t;
        }
      }
    }
  }
}

// 戻りの辺のブロック m の写しのうち、cp が書くレジスタの前の値を、別のレジスタに残すもの（cp より前にあり、その先が後で
// 書かれない）。なければ NULL
static IrInst *ir_saved_copy(IrBlock *m, IrInst *cp, IrInst *dst) {
  IrInst *save = NULL;
  for (IrInst *in = m->first; in != m->last; in = in->next) {
    if (in->op != IR_COPY || ir_emits_nothing(in))
      continue;
    IrInst *d = in->b ? in->b : in;
    if (save && d->reg == (save->b ? save->b : save)->reg && d->fp == dst->fp)
      return NULL;
    if (in == cp) {
      if (!save)
        return NULL;
    } else if (!save && in->a->op != IR_CONST && in->a->reg == dst->reg && in->a->fp == dst->fp && !in->a->spill && d->fp == dst->fp) {
      save = in;
    }
  }
  return save;
}

// 写しを出し終えて空いた m を、bb から f へ抜ける辺に置き、抜けた先で使う v を save の先から戻す（while (b) { t = a % b; a = b;
// b = t; } return a; など。2026-12-29。1 回ごとの分岐が 1 つ減り、抜けるときに写しが 1 つ増える）
static void ir_restore_on_exit(IrBlock *bb, IrBlock *m, IrBlock *f, int k, IrInst *save, IrInst *v) {
  IrInst *cp = ir_new(IR_COPY);
  cp->a = save->b ? save->b : save;
  cp->b = v;
  cp->fp = v->fp;
  cp->fsz = v->fsz;
  ir_insert_before(m->last, cp);
  bb->succ[k] = m;
  m->succ[0] = f;
  m->npreds = 1;
  m->preds[0] = bb;
  for (int q = 0; q < f->npreds; q++)
    if (f->preds[q] == bb)
      f->preds[q] = m;
  // 並びを bb のすぐ後に
  int from = 0, n = 0;
  while (from < ir_norder && ir_order[from] != m)
    from++;
  memmove(ir_order + from, ir_order + from + 1, sizeof(IrBlock *) * (ir_norder - from - 1));
  while (ir_order[n] != bb)
    n++;
  memmove(ir_order + n + 2, ir_order + n + 1, sizeof(IrBlock *) * (ir_norder - n - 2));
  ir_order[n + 1] = m;
  for (int i = 0; i < ir_norder; i++)
    ir_order[i]->order = i;
}

void ir_hoist_edge_copies(void) {
  for (int i = 0; i < ir_norder; i++) {
    IrBlock *bb = ir_order[i];
    IrInst *br = bb->last;
    if (!br || br->op != IR_CBR || bb->nsucc != 2)
      continue;
    // 分岐が比べの結果（フラグ）で決まるなら、写しは何も壊さない。値で分岐する（cbz・tbz。2026-12-23）なら、その値の
    // レジスタに書く写しは寄せられない
    IrInst *c = br->a;
    bool flags = ir_fused[c->id] && (c->op == IR_CMP || c->op == IR_FCMP);
    IrInst *rd[4] = {c, ir_fused[c->id] ? c->a : NULL, ir_fused[c->id] ? c->b : NULL, ir_fused[c->id] ? c->c : NULL};
    if (!flags && (c->op == IR_CALL || c->fp))
      continue;       // 戻り値のレジスタ（w0）のまま調べる形
    for (int k = 0; k < 2; k++) {
      IrBlock *m = bb->succ[k], *f = bb->succ[1 - k];
      if (m == f || m->npreds != 1 || !m->last || m->last->op != IR_BR || m->succ[0] == m)
        continue;
      // ループの戻りの辺だけ（ほかの辺では、たまにしか通らない側の写しを毎回動かすことになる）
      IrBlock *h0 = m->succ[0];
      if (!h0->idom || !bb->idom || !ir_dominates(h0, bb))
        continue;
      int n = 0;
      bool ok = true;
      IrInst *save = NULL, *back = NULL;    // 抜けた先で使う、写す前の値 back は、save の先に残っている
      for (IrInst *in = m->first; in != m->last && ok; in = in->next) {
        if (in->op != IR_COPY) {
          ok = ir_emits_nothing(in);
          continue;
        }
        if (ir_emits_nothing(in))
          continue;
        IrInst *dst = in->b ? in->b : in;
        if (!dst->reg || dst->spill || ++n > IR_HOIST_COPIES_MAX) {
          ok = false;
          break;
        }
        for (int w = 0; w < 4 && !flags; w++)
          if (rd[w] && rd[w]->reg == dst->reg && !dst->fp)
            ok = false;
        // もう一方の後続の入口で、同じレジスタの値が生きていないか
        for (int w = 0; w < IR_SET_WORDS(ir_nlive) && ok; w++)
          for (uint64_t bits = f->live_in[w]; bits && ok; bits &= bits - 1) {
            IrInst *v = ir_vals[ir_live_ids[w * 64 + ir_ctz(bits)]];
            if (!v || v->reg != dst->reg || v->fp != dst->fp)
              continue;
            ok = !back && !m->jmp_id && !v->spill && (save = ir_saved_copy(m, in, dst)) != NULL;
            back = v;
          }
      }
      if (!ok || n == 0)
        continue;
      // 写しを分岐の前へ（比べと分岐の間。写しはフラグを変えない）
      for (IrInst *in = m->first, *next; in != m->last; in = next) {
        next = in->next;
        ir_remove(in);
        ir_insert_before(br, in);
      }
      IrBlock *h = m->succ[0];
      bb->succ[k] = h;
      for (int q = 0; q < h->npreds; q++)
        if (h->preds[q] == m)
          h->preds[q] = bb;
      m->npreds = 0;
      if (back)
        ir_restore_on_exit(bb, m, f, 1 - k, save, back);
      break;
    }
  }
}

// 分岐の前に寄せられなかった戻りの写し（抜けた先でも、写す前の値を使う）のブロック m は、ループの頭 h のすぐ前に置く（2026-12-23）:
//   … b.ge 出口; 写し; b h      →      m: 写し; h: …; b.lt m
// 1 回ごとの分岐が 1 つ減る（SHA-256 の a〜h の入れ替えなど）。前から h に落ちてきていたところは、b h で入る（1 回だけ）。
// レジスタの割り当ての後に、出す順番だけを変える
void ir_place_edge_copies(void) {
  for (int i = 0; i + 2 < ir_norder; i++) {
    IrBlock *bb = ir_order[i], *m = ir_order[i + 1];
    if (!bb->last || bb->last->op != IR_CBR || bb->nsucc != 2 || !m->last || m->last->op != IR_BR || m->npreds != 1 ||
        m->preds[0] != bb || m->jmp_id)
      continue;
    IrBlock *h = m->succ[0], *out = bb->succ[0] == m ? bb->succ[1] : bb->succ[0];
    // 抜けた先が m のすぐ後にあること（でなければ分岐は減らない）
    if (h == m || out == m || ir_order[i + 2] != out || !h->idom || !bb->idom || !ir_dominates(h, bb))
      continue;
    int n = 0;
    for (IrInst *in = m->first; in != m->last; in = in->next)
      n += !ir_emits_nothing(in);
    int k = i;
    while (k > 0 && ir_order[k] != h)
      k--;
    if (n == 0 || k == 0 || ir_order[k] != h)
      continue;
    memmove(ir_order + k + 1, ir_order + k, sizeof(IrBlock *) * (i + 1 - k));
    ir_order[k] = m;
    for (int j = k; j <= i + 1; j++)
      ir_order[j]->order = j;
  }
}

static bool ir_only_branch(IrBlock *b) {
  if (!b->last || b->last->op != IR_BR || b->jmp_id || b->succ[0] == b)
    return false;
  IrInst *in = b->first;
  while (in != b->last && ir_emits_nothing(in))
    in = in->next;
  return in == b->last;
}

// 何も出さずに先へ飛ぶだけのブロックを、並びから外す（2026-12-23）。飛んでくる側は、もうその先へ直接飛ぶ（ir_thread）。並びに
// 残っていると、前のブロックが後ろのブロックへ落ちて進めず、b が 1 つ余る。先もそうしたブロックのものは残す（中身の
// ない無限ループの輪で、たどり着く所をなくさない）
void ir_drop_empty_blocks(void) {
  int k = 1, nmain = ir_nmain;
  for (int i = 1; i < ir_norder; i++) {
    if (i == nmain)
      ir_nmain = k;
    if (!ir_only_branch(ir_order[i]) || ir_only_branch(ir_order[i]->succ[0]))
      ir_order[k++] = ir_order[i];
  }
  if (nmain == ir_norder)
    ir_nmain = k;
  ir_norder = k;
  for (int i = 0; i < k; i++)
    ir_order[i]->order = i;
}
