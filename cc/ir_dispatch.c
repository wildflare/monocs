// 中間表現の出力: 表引きの switch に戻る分岐を、振り分けの写しに替える（2027-01-01）
//
//   for (;;) switch (*pc++) { case A: …; break; … }      b 頭   →   ldr・cmp・b.hi・adr・ldrsw・add・br
//
// 命令を解釈するプログラムでは、1 命令ごとに「頭へ戻り、次の命令を読み、表で飛ぶ」。飛ぶ所（br）が 1 つだけだと、行き先の予想が
// 当たりにくい。case の終わりごとに振り分けを写せば、命令の続き方ごとに別の br になり、戻る分岐も 1 つ減る（計算型の goto で
// 書いたのと同じ形。goto *p は ir_emit_inst.c の IR_BR が同じことをする）。
//
// レジスタの割り当てが済んだ後に写すので、値の流れは変わらない。表は元のものを使う。

#include "ir_int.h"

#define MAX_PATH  6       // 写すブロックの数
#define MAX_INSTS 14      // 写す命令の数（分岐を除く）
#define MIN_FROM  4       // 戻ってくる分岐がこれより少なければしない（ふつうの switch）
#define MAX_TOTAL 6000    // 1 つの関数で増やす命令の数
#define MAX_VALS  100000  // これより大きい関数ではしない（写しから表まで adr が届くのは 1MB）

static bool can_copy(IrInst *in) {
  switch (in->op) {
  case IR_CALL: case IR_ASM: case IR_ASMOUT: case IR_MEMCPY: case IR_MEMZERO: case IR_ALLOCA: case IR_PARAM_STRUCT:
  case IR_CAS: case IR_XCHG: case IR_LABELADDR: case IR_FSQRT: case IR_RET: case IR_UNREACH: case IR_INDBR:
    return false;
  default:
    return true;
  }
}

// b から表引きの分岐までのブロックを path[n] から並べて、数を返す。写せない形なら 0。途中の条件分岐は、表引きに着くほうへ進む
// （範囲の外なら default へ行く分岐や、Lua の「止める頼みが来ていれば」のような確かめ。もう一方は元の所へ飛ぶ）
static int find_path(IrBlock *b, IrBlock **path, int n, int *insts) {
  for (int i = 0; i < n; i++)
    if (path[i] == b)
      return 0;
  if (n == MAX_PATH || !b->last || b->jmp_id)
    return 0;
  path[n++] = b;
  for (IrInst *in = b->first; in != b->last; in = in->next) {
    if (ir_emits_nothing(in))
      continue;
    if (!can_copy(in) || ++*insts > MAX_INSTS)
      return 0;
  }
  switch (b->last->op) {
  case IR_SWTAB:
    return n;
  case IR_BR:
    return find_path(ir_thread(b->succ[0]), path, n, insts);
  case IR_CBR: {
    int k = *insts + 1, k0 = k, k1 = k;
    IrBlock *t = ir_thread(b->succ[0]), *f = ir_thread(b->succ[1]), *alt[MAX_PATH];
    memcpy(alt, path, sizeof(alt[0]) * n);
    int n0 = find_path(t, path, n, &k0), n1 = find_path(f, alt, n, &k1);
    if (n1 && (!n0 || k1 < k0)) {
      memcpy(path, alt, sizeof(alt[0]) * n1);
      *insts = k1;
      return n1;
    }
    *insts = k0;
    return n0;
  }
  default:
    return 0;
  }
}

// 関数の出力の前に: 写しに替える行き先に印を付け、写しの中の分岐の行き先を ref に足す
void ir_mark_dispatch(bool *ref) {
  ir_dispatch_to = NULL;
  if (!opt_unroll || ir_nvals > MAX_VALS)
    return;
  int *from = NULL;
  for (int i = 0; i < ir_norder && !from; i++)
    if (ir_order[i]->last && ir_order[i]->last->op == IR_SWTAB)
      from = ir_alloc(sizeof(int) * ir_nblocks);
  if (!from)
    return;
  for (int i = 0; i < ir_nmain; i++) {
    IrBlock *bb = ir_order[i];
    if (bb->last && bb->last->op == IR_BR)
      from[ir_thread(bb->succ[0])->id]++;
  }
  ir_dispatch_to = ir_alloc(ir_nblocks);
  IrBlock *path[MAX_PATH];
  int total = 0;
  for (int i = 0; i < ir_norder; i++) {
    IrBlock *b = ir_order[i];
    int insts = 0, n = from[b->id] >= MIN_FROM ? find_path(b, path, 0, &insts) : 0;
    if (!n || total + from[b->id] * (insts + 6) > MAX_TOTAL)
      continue;
    total += from[b->id] * (insts + 6);
    ir_dispatch_to[b->id] = true;
    ref[b->id] = true;
    for (int k = 0; k < n; k++)
      if (path[k]->last->op == IR_CBR)
        for (int s = 0; s < 2; s++)
          ref[ir_thread(path[k]->succ[s])->id] = true;
  }
}

// to への分岐の代わりに、そこから表引きの分岐までを出す。しないなら false
bool ir_emit_dispatch(IrBlock *to) {
  if (!ir_dispatch_to || !ir_dispatch_to[to->id])
    return false;
  IrBlock *path[MAX_PATH];
  int insts = 0, n = find_path(to, path, 0, &insts);
  for (int k = 0; k < n; k++)
    for (IrInst *in = path[k]->first; in; in = in->next)
      if (in->op == IR_SWTAB)
        ir_emit_swtab(in, path[k], true);
      else
        ir_emit_inst(in, path[k], k + 1 < n ? path[k + 1] : NULL);
  return true;
}
