// 中間表現: ベクトルの命令の出力（AArch64 の NEON）

#include "../ir_int.h"

// ベクトルのレジスタ v（IR_VEC の値）を、並びの名前（v16.4s など）で
AOp ir_varr(AOp r, const char *arr) {
  char b[32];
  int n = 0;
  b[n++] = 'v';
  n += ao_putd(b + n, r.r);
  strcpy(b + n, arr);
  return aText(b);
}

// ベクトルの計算
void ir_emit_vec(IrInst *in) {
  static const char *const names[] = {
    [VO_ADD] = "add", [VO_SUB] = "sub", [VO_MUL] = "mul", [VO_AND] = "and", [VO_OR] = "orr", [VO_XOR] = "eor",
    [VO_MLA] = "mla", [VO_MLS] = "mls", [VO_NEG] = "neg", [VO_NOT] = "mvn", [VO_FADD] = "fadd", [VO_FSUB] = "fsub",
    [VO_FMUL] = "fmul", [VO_FMLA] = "fmla", [VO_FMLS] = "fmls", [VO_FNEG] = "fneg", [VO_SMAX] = "smax",
    [VO_SMIN] = "smin", [VO_UMAX] = "umax", [VO_UMIN] = "umin", [VO_SCVTF] = "scvtf", [VO_UCVTF] = "ucvtf",
    [VO_FCVTZS] = "fcvtzs", [VO_FCVTZU] = "fcvtzu", [VO_ADDV] = "addv", [VO_SMAXV] = "smaxv", [VO_SMINV] = "sminv",
    [VO_UMAXV] = "umaxv", [VO_UMINV] = "uminv", [VO_UXTL] = "ushll", [VO_SXTL] = "sshll", [VO_UXTL2] = "ushll2",
    [VO_SXTL2] = "sshll2", [VO_XTN] = "uzp1", [VO_XTN_HI] = "uzp2", [VO_SHRN] = "shrn", [VO_SHRN2] = "shrn2",
    [VO_USHR] = "ushr", [VO_SSHR] = "sshr", [VO_SHL] = "shl", [VO_UHADD] = "uhadd", [VO_URHADD] = "urhadd",
    [VO_UADDLP] = "uaddlp", [VO_SADDLP] = "saddlp", [VO_UADALP] = "uadalp", [VO_SADALP] = "sadalp",
    [VO_CMEQ] = "cmeq", [VO_CMGT] = "cmgt", [VO_CMGE] = "cmge", [VO_CMHI] = "cmhi", [VO_CMHS] = "cmhs",
    [VO_FCMEQ] = "fcmeq", [VO_FCMGT] = "fcmgt", [VO_FCMGE] = "fcmge", [VO_BSL] = "bsl",
  };
  int op = (int)in->imm;
  bool bits = op == VO_AND || op == VO_OR || op == VO_XOR || op == VO_NOT || op == VO_BSL;
  // レーンの並び（幅で引く）: ふつう、下の半分だけ
  static const char *const full[] = {[1] = ".16b", [2] = ".8h", [4] = ".4s", [8] = ".2d"};
  static const char *const half[] = {[1] = ".8b", [2] = ".4h", [4] = ".2s"};
  const char *arr = bits ? ".16b" : full[in->size];
  if (op >= VO_ADDV) {
    AOp v = ir_fsrcA(in->a, 30);
    char t[8] = {in->size == 1 ? 'b' : in->size == 2 ? 'h' : 's', '3', '0'};
    E2(names[op], aText(t), ir_varr(v, arr));
    E2("fmov", aWof(ir_dstA(in)), aF(30, 4));     // 上は 0
    ir_finish_dstA(in);
    return;
  }
  AOp d = ir_fdstA(in);
  if (op == VO_ZERO) {
    E2("movi", ir_varr(d, ".2d"), aI(0));
    ir_finish_fdstA(in);
    return;
  }
  if (op == VO_PAIR) {
    E2("fmov", aF(d.r, 8), ir_srcA(in->a, aX(16)));
    E2("mov", ir_varr(d, ".d[1]"), ir_srcA(in->b, aX(16)));
    ir_finish_fdstA(in);
    return;
  }
  if (op == VO_DUP) {
    if (in->a->fp)
      E2("dup", ir_varr(d, arr), ir_varr(ir_fsrcA(in->a, 31), in->size == 8 ? ".d[0]" : ".s[0]"));
    else
      E2("dup", ir_varr(d, arr), aWof(ir_srcA(in->a, aX(16))));
    ir_finish_fdstA(in);
    return;
  }
  AOp a = ir_fsrcA(in->a, 30);
  // 入力と結果のレーンの幅が違うもの、ずらす量のあるもの
  switch (op) {
  case VO_UXTL: case VO_SXTL:
    E3(names[op], ir_varr(d, arr), ir_varr(a, half[in->size / 2]), aI(0));
    ir_finish_fdstA(in);
    return;
  case VO_UXTL2: case VO_SXTL2:
    E3(names[op], ir_varr(d, arr), ir_varr(a, full[in->size / 2]), aI(0));
    ir_finish_fdstA(in);
    return;
  case VO_UADDLP: case VO_SADDLP:
    E2(names[op], ir_varr(d, arr), ir_varr(a, full[in->size / 2]));
    ir_finish_fdstA(in);
    return;
  case VO_USHR: case VO_SSHR: case VO_SHL:
    E3(names[op], ir_varr(d, arr), ir_varr(a, arr), aI(in->shift));
    ir_finish_fdstA(in);
    return;
  case VO_SHRN:
    E3(names[op], ir_varr(d, half[in->size]), ir_varr(a, full[in->size * 2]), aI(in->shift));
    ir_finish_fdstA(in);
    return;
  }
  if (!in->b && !in->c) {
    E2(names[op], ir_varr(d, arr), ir_varr(a, arr));
    ir_finish_fdstA(in);
    return;
  }
  AOp b = in->b ? ir_fsrcA(in->b, 31) : a;
  if (!in->c) {
    E3(names[op], ir_varr(d, arr), ir_varr(a, arr), ir_varr(b, arr));
    ir_finish_fdstA(in);
    return;
  }
  // 積和は、足す側のレジスタに書く。結果のレジスタが掛ける側と同じなら、v29 で計算して写す
  AOp c = ir_fsrcA(in->c, 29);
  AOp t = !ao_same(d, c) && (ao_same(d, a) || ao_same(d, b)) ? aF(29, VEC_FSZ) : d;
  if (!ao_same(t, c))
    E2("mov", ir_varr(t, ".16b"), ir_varr(c, ".16b"));
  if (op == VO_SHRN2)
    E3(names[op], ir_varr(t, arr), ir_varr(a, full[in->size * 2]), aI(in->shift));
  else if (op == VO_UADALP || op == VO_SADALP)
    E2(names[op], ir_varr(t, arr), ir_varr(a, full[in->size / 2]));
  else
    E3(names[op], ir_varr(t, arr), ir_varr(a, arr), ir_varr(b, arr));
  if (!ao_same(t, d))
    E2("mov", ir_varr(d, ".16b"), ir_varr(t, ".16b"));
  ir_finish_fdstA(in);
}

// ld2〜ld4・st2〜st4 のレジスタの並び（続いた番号が要るので、作業用の v29〜v31 の終わりの m 個。4 個のときは v28 も。
// ir_regalloc.c は、4 個のものがある関数で v28 を割り当てない）
static AOp ir_vlist(int m, int size, char *buf, int cap) {
  static const char *const arr[] = {[1] = ".16b", [2] = ".8h", [4] = ".4s", [8] = ".2d"};
  snprintf(buf, cap, "{v%d%s-v31%s}", 32 - m, arr[size], arr[size]);
  return aText(buf);
}

void ir_emit_vld(IrInst *in) {
  IrInst *ld = in->op == IR_VLD ? in : in->a;
  int m = (int)ld->imm, r = 32 - m + (in == ld ? 0 : (int)in->imm);
  char buf[32];
  if (in == ld) {
    static const char *const names[] = {[2] = "ld2", [3] = "ld3", [4] = "ld4"};
    AOp list = ir_vlist(m, in->size, buf, sizeof buf);
    E2(names[m], list, aMem(ir_srcA(in->a, aX(16)), 0));
  }
  if (in->reg)      // 逃がした値なら、作業用のレジスタを通さずにそのまま書く（残りの順の値を壊さない）
    E2("mov", ir_varr(aF(in->reg - 32, VEC_FSZ), ".16b"), ir_varr(aF(r, VEC_FSZ), ".16b"));
  else if (in->spill)
    E2("str", aF(r, VEC_FSZ), ir_fmem(in->spill, VEC_FSZ, aX(16)));
}

void ir_emit_vst(IrInst *in) {
  static const char *const names[] = {[2] = "st2", [3] = "st3", [4] = "st4"};
  int m = in->nargs;
  char buf[32];
  for (int i = 0; i < m; i++) {
    AOp d = aF(32 - m + i, VEC_FSZ), v = ir_fsrcA(in->args[i], 32 - m + i);
    if (!ao_same(d, v))
      E2("mov", ir_varr(d, ".16b"), ir_varr(v, ".16b"));
  }
  AOp list = ir_vlist(m, in->size, buf, sizeof buf);
  E2(names[m], list, aMem(ir_srcA(in->a, aX(16)), 0));
}
