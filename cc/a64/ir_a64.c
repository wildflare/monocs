// slimcc-a64: 中間表現のコード生成の、AArch64 のターゲットの記述
//
// ここにあるもの: 値に割り当てるレジスタの組と順、呼び出し規約（AAPCS64）で決まったレジスタで受け渡す値、
// 命令に埋め込める即値、レジスタなしで使える定数。命令を出すところは ir_emit*.c、命令の並べ替えの
// Cortex-A53 の模型は sched_model.c。中間表現を作る・最適化する部分に残っている AArch64 の前提は、
// docs/slimcc-codegen.md の「ターゲットに依存するところ」にまとめてある（別の CPU を足すときの手がかり）。

#include "../ir_int.h"

TLS bool ir_reg_used[64];

// 決まったレジスタで受け渡す値（2026-11-27）: 呼び出しの引数に使って終わる値はその引数のレジスタ、
// 呼び出しの戻り値と return する値は x0（浮動小数点は v0〜v7。2026-12-28）。値の番号 → 値のレジスタの番号（0 はなし）
static void ir_fix_hint(uint8_t *preg, IrInst *v, IrInst *user, int r) {
  if (r >= 0 && r <= 7 && v->id <= ir_nvals && v->end == user->pos && !preg[v->id])
    preg[v->id] = v->fp ? 32 + r : ir_low_reg(r);
}

uint8_t *ir_fixed_hints(void) {
  uint8_t *preg = ir_alloc(ir_nvals + 1);
  for (int i = 0; i < ir_norder; i++)
    for (IrInst *in = ir_order[i]->first; in; in = in->next) {
      if (in->op == IR_CALL) {
        if (in->size && !in->ty && in->id <= ir_nvals)
          preg[in->id] = in->fp ? 32 : IR_X0;
        IrInst *x1 = in->next;
        if (x1 && x1->op == IR_X1 && !x1->fp && x1->id <= ir_nvals)
          preg[x1->id] = 1;
        for (int k = 0; k < in->nargs; k++)
          if (!(in->argtys && in->argtys[k]))
            ir_fix_hint(preg, in->args[k], in, in->argregs[k]);
      } else if (in->op == IR_RET) {
        for (int k = 0; k < in->nargs; k++)
          ir_fix_hint(preg, in->args[k], in, k);
        if (!in->nargs && in->a && !in->ty)
          ir_fix_hint(preg, in->a, in, 0);
      }
    }
  return preg;
}

// x0〜x7 を値に割り当ててよいか（2026-11-16）: x0〜x7 を作業用に使う命令がない。前は x0〜x7 をいつも割り当てず、
// 小さな葉の関数（fnv_hash など）でも退避の要る x19〜 を使い、入口と出口で保存・復元していた（GCC は x0〜x7 も使う）。
// 2026-11-27 から関数を呼ぶ関数でも（呼び出しをまたぐ値は x19〜 のまま。呼び出しの引数は並列に写す ir_par_move）。
// 構造体の引数（x0〜x7 に読み込みながら写す）のある関数は使わない。16 バイトの構造体の戻り値の 2 語目（IR_X1）は、呼び出しの
// すぐ後に x1 から取るので、1 語目を x1 に置かなければよい（ir_scan_free。2026-12-29。前は、この命令が 1 つでもある関数では
// x0〜x7 を使わず、jq の jv・QuickJS の JSValue などを受け渡しするたびに、値を行き来させていた）。
// 構造体のコピー（IR_MEMCPY。逃がした土台を x6・x7 に読む）のある関数では x6・x7 だけ使わない（*no67。2026-11-27）
bool ir_low_ok(bool *no67) {
  *no67 = false;
  for (int i = 0; i < ir_norder; i++)
    for (IrInst *in = ir_order[i]->first; in; in = in->next)
      switch (in->op) {
      case IR_MEMCPY:
        *no67 = true;
        break;
      case IR_ASM: case IR_ASMOUT: case IR_PARAM_STRUCT:
      case IR_CAS: case IR_XCHG:
        return false;
      case IR_CALL:
        for (int k = 0; in->argtys && k < in->nargs; k++)
          if (in->argtys[k])
            return false;
        break;
      default:
        break;
      }
  return true;
}

// v0〜v7 を値に割り当ててよいか（2026-12-28。前は、小さなループでも退避の要る v8〜v15 を使い、入口と出口で保存・復元していた）:
// 呼び出しの引数（並列に写す）・結果と、return する値・受け取る引数のほかに、v0〜v7 を使う命令がない
bool ir_low_fp_ok(void) {
  for (int i = 0; i < ir_norder; i++)
    for (IrInst *in = ir_order[i]->first; in; in = in->next)
      switch (in->op) {
      case IR_ASM: case IR_ASMOUT: case IR_PARAM_STRUCT:
        return false;
      case IR_X1:
        if (in->fp)
          return false;
        break;
      case IR_CALL:
        for (int k = 0; in->argtys && k < in->nargs; k++)
          if (in->argtys[k])
            return false;
        break;
      default:
        break;
      }
  return true;
}

// 定数の掛け算 c が (2^k + 1) × 2^m なら 1、(2^k - 1) × 2^m なら -1（k ≥ 1、2^k - 1 は 3 以上）、ほかは 0。
// 2 のべき乗は IR_SHL に簡約される
int ir_mul_shape(int64_t c, int *k, int *m, bool *dummy) {
  (void)dummy;
  if (c <= 2)
    return 0;
  int mm = 0;
  uint64_t u = (uint64_t)c;
  while (!(u & 1))
    u >>= 1, mm++;
  if (u < 3)
    return 0;
  for (int kk = 1; kk < 32; kk++) {
    if (u == (1ULL << kk) + 1 || (u == (1ULL << kk) - 1 && kk >= 2)) {
      if (k)
        *k = kk;
      if (m)
        *m = mm;
      return u == (1ULL << kk) + 1 ? 1 : -1;
    }
  }
  return 0;
}

// 即値として命令に埋め込める定数（その命令の第 2 オペランド）
// AND・ORR・EOR の論理即値（ビットの塊をくり返した形）にできるか。width は 32 か 64
static bool ir_bitmask_imm(uint64_t v, int width) {
  if (width == 32)
    v = (uint32_t)v | (uint64_t)(uint32_t)v << 32;
  if (v == 0 || v == ~(uint64_t)0)
    return false;
  int e = 64;     // くり返しのいちばん小さい単位（2・4・8・16・32・64 ビット）
  while (e > 2) {
    int h = e / 2;
    uint64_t m = ((uint64_t)1 << h) - 1;
    if ((v & m) != ((v >> h) & m))
      break;
    e = h;
  }
  uint64_t m = e == 64 ? ~(uint64_t)0 : ((uint64_t)1 << e) - 1, x = v & m;
  for (int r = 0; r < e; r++) {     // 回すと下から続いた 1 になるか
    uint64_t y = r ? ((x >> r) | (x << (e - r))) & m : x;
    if ((y & (y + 1)) == 0)
      return true;
  }
  return false;
}

bool ir_imm_operand(IrInst *user, IrInst *v) {
  if (user->op == IR_FCMP && user->b == v && v->op == IR_FCONST && v->imm == 0)
    return true; // fcmp d, #0.0
  if (v->op != IR_CONST || user->b != v)
    return false;
  switch (user->op) {
  case IR_ADD:
  case IR_SUB:
  case IR_CMP:
    // 負なら逆の命令（sub・add・cmn）の即値（2026-11-27）
    return v->imm > -4096 && v->imm < 4096;
  case IR_MUL:
    return !user->mreg && ir_mul_shape(v->imm, NULL, NULL, NULL) != 0;   // ずらす命令と足し算・引き算（2026-11-27）
  case IR_SHL:
  case IR_SHR:
  case IR_SAR:
    // lsl・lsr・asr #n（2026-11-21）。x の形なら 63 まで（2026-12-18。前は w の形に合わせて 32 未満だけで、ビット
    // フィールドを読む x << 63 などの量をレジスタに作り、ループの外に出していた）
    return v->imm >= 0 && v->imm < (ir_shift_x_form(user) ? 64 : 32);
  case IR_ROR:
    return true;    // 量は 1〜幅 - 1（ir_match_ror）
  case IR_AND:
  case IR_OR:
  case IR_XOR:
    // 論理即値（2026-12-18）。w の形でも x の形でも書けるものだけ。x & 2^k を tbz にまとめたもの（ir_mark_fused が
    // 定数を作らないと数えた）は除く
    if (user->op == IR_AND && ir_fused && ir_fused[user->id])
      return false;
    return ir_bitmask_imm((uint64_t)v->imm, 64) && ir_bitmask_imm((uint64_t)v->imm, 32);
  default:
    return false;
  }
}

// IR_SELECT が定数を選ぶだけか: 1・0 なら 1、0・1 なら -1（cset）、-1・0 なら 2、0・-1 なら -2（csetm）、ほかは 0
int ir_select_cset(IrInst *in) {
  IrInst *b = in->b, *c = in->c;
  if (b->op != IR_CONST || c->op != IR_CONST || b->fp || c->fp)
    return 0;
  if (b->imm == 1 && c->imm == 0)
    return 1;
  if (b->imm == 0 && c->imm == 1)
    return -1;
  if (b->imm == -1 && c->imm == 0)
    return 2;
  if (b->imm == 0 && c->imm == -1)
    return -2;
  return 0;
}

// インラインアセンブリの文字列が、フレーム・戻り番地・作業用のレジスタに頼るか（頼るものは、ほかの関数の中に展開しない）
bool ir_asm_uses_frame(const char *s) {
  static const char *const bad[] = {"sp", "x29", "x30", "w29", "w30", "lr", "fp", "x19", "x20", "ret", "eret"};
  for (int k = 0; k < (int)(sizeof(bad) / sizeof(*bad)); k++)
    if (strstr(s, bad[k]))
      return true;
  return false;
}
