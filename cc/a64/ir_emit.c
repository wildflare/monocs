// 中間表現: 命令を出す補助（即値・番地・レジスタの出し入れ・ラベル）

#include "../ir_int.h"

static TLS bool ir_rec_vol;    // 今出している命令は volatile・アトミックの読み書き

void ir_insn(const char *mn, int nop, AOp a, AOp b, AOp c, AOp d) {
  ir_rec_reserve();
  IrRec *r = &ir_recs[ir_nrecs++];
  r->kind = IRR_INSN;
  r->mn = mn;
  r->nop = (uint8_t)nop;
  r->file = (uint16_t)ir_rec_file;
  r->line = (uint32_t)ir_rec_line;
  r->vol = ir_rec_vol;
  r->s = NULL;
  r->len = 0;
  r->op[0] = a;
  r->op[1] = b;
  r->op[2] = c;
  r->op[3] = d;
}

// 型付きの補助（gen_core.c の mov_imm・add_imm・mem_op・gen_sym_addr と同じ命令を出す）
void ir_mov_imm(AOp reg, int64_t v) {
  bool is64 = reg.c == 'x';
  uint64_t val = is64 ? (uint64_t)v : (uint32_t)v;
  int n = is64 ? 4 : 2;
  int zero = 0, ones = 0;
  for (int i = 0; i < n; i++) {
    uint16_t c = val >> (16 * i);
    zero += (c == 0);
    ones += (c == 0xFFFF);
  }
  bool first = true;
  if (ones > zero) {
    for (int i = 0; i < n; i++) {
      uint16_t c = val >> (16 * i);
      if (c == 0xFFFF)
        continue;
      if (first)
        E3("movn", reg, aI((uint16_t)~c), aShift("lsl", 16 * i));
      else
        E3("movk", reg, aI(c), aShift("lsl", 16 * i));
      first = false;
    }
    if (first)
      E2("movn", reg, aI(0));
    return;
  }
  for (int i = 0; i < n; i++) {
    uint16_t c = val >> (16 * i);
    if (c == 0)
      continue;
    if (first)
      E3("movz", reg, aI(c), aShift("lsl", 16 * i));
    else
      E3("movk", reg, aI(c), aShift("lsl", 16 * i));
    first = false;
  }
  if (first)
    E2("movz", reg, aI(0));
}

void ir_add_imm(AOp dst, AOp src, int64_t val) {
  if (val == 0) {
    if (!ao_same(dst, src))
      E2("mov", dst, src);
    return;
  }
  const char *op = val < 0 ? "sub" : "add";
  uint64_t a = val < 0 ? -(uint64_t)val : (uint64_t)val;
  if (a < 4096) {
    E3(op, dst, src, aI((int64_t)a));
    return;
  }
  if (a < (1 << 24)) {
    E4(op, dst, src, aI((int64_t)(a >> 12)), aShift("lsl", 12));
    if (a & 0xFFF)
      E3(op, dst, dst, aI((int64_t)(a & 0xFFF)));
    return;
  }
  AOp tmp = ao_same(src, aX(16)) ? aX(17) : aX(16);
  ir_mov_imm(tmp, (int64_t)a);
  E3(op, dst, src, tmp);
}

// フレームの読み書き（局所変数・逃がした値。x29 + ofs、ofs は負）を 1 命令で（2026-11-21）。x29 からは
// -256 までしか届かず、遠いと sub と ldr の 2 命令になっていた（QuickJS の JS_CallInternal で命令の 1/4）。
// フレームの底（x29 - frame）を土台にすれば正のオフセットで、8 バイトなら 32KB まで 1 命令。土台は sp
// （関数の中で動かないとき。スタックの引数を書く間は ir_sp_adj だけ下がっている）か、alloca のある関数は
// x28（入口で mov x28, sp。割り当てない）
TLS AOp ir_fbase;          // 土台（ir_fbase_on のとき）
TLS bool ir_fbase_on;
TLS int64_t ir_fbase_frame; // 土台は x29 - これ
TLS int64_t ir_sp_adj;      // 土台が sp のとき、今 sp を下げている量

// 小さなフレーム（2026-12-23。ir_emit_fn2）: 入口の stp x29, x30, [sp, #-N]! で全部を 1 度に取り、x29 をフレームの底に置く
// （GCC と同じ形。sp を動かす命令が 1 つずつ減る）。中間表現の番号は「x29 を頭に置いたとき」のまま（負: 局所変数など、
// 16 以上: スタックで渡された引数）なので、出すときに読み替える。0 なら今までの形
TLS int ir_small_frame;
TLS bool ir_ret_here;

int64_t ir_fofs(int64_t ofs) {
  if (!ir_small_frame)
    return ofs;
  return ofs < 0 ? ofs + ir_small_frame : ofs + ir_small_frame - 16;
}

AOp ir_fmem(int64_t ofs, int sz, AOp scratch) {
  if (ir_fbase_on) {
    int64_t x = ofs + ir_fbase_frame + (ir_fbase.r == 32 ? ir_sp_adj : 0);
    if (x >= 0 && x % sz == 0 && x / sz <= 4095)
      return aMem(ir_fbase, x);
  }
  return ir_memop(ir_fofs(ofs), aX(29), sz, scratch);
}

// 大域変数のページ（IR_GADDR の page）
void ir_e_page(AOp reg, IrInst *v) {
  AOp s = aSym(gen_symbol(v->sym), AS_PLAIN);
  s.imm = v->imm;
  E2("adrp", reg, s);
}

void ir_e_symaddr(AOp reg, Obj *var) {
  const char *sym = gen_symbol(var);
  if (use_direct(var)) {
    E2("adrp", reg, aSym(sym, AS_PLAIN));
    E3("add", reg, reg, aSym(sym, AS_LO12));
  } else {
    E2("adrp", reg, aSym(sym, AS_GOT));
    E2("ldr", reg, aMemGot(reg, sym));
  }
}

// 関数を呼ぶ（直接か、GOT から）
void ir_call_sym(Obj *fn) {
  if (use_direct(fn) || opt_use_plt) {
    E1("bl", aSym(gen_symbol(fn), AS_PLAIN));
  } else {
    E2("adrp", aX(17), aSym(gen_symbol(fn), AS_GOT));
    E2("ldr", aX(17), aMemGot(aX(17), gen_symbol(fn)));
    E1("blr", aX(17));
  }
}

AOp ir_srcA(IrInst *v, AOp scratch) {
  if (v->reg)
    return aX(ir_phys(v->reg));
  if (v->op == IR_CONST && v->imm == 0)
    return aXZR();
  if (!v->spill) {
    if (v->op == IR_CONST) {
      ir_mov_imm(scratch, v->imm);
      return scratch;
    }
    if (ir_page_addr(v)) {
      ir_e_page(scratch, v);
      return scratch;
    }
    internal_error();
  }
  E2("ldr", scratch, ir_fmem(v->spill, 8, scratch));
  return scratch;
}

AOp ir_base_srcA(IrInst *v, AOp scratch) {
  AOp r = ir_srcA(v, scratch);
  if (r.r == 31) {
    E2("mov", scratch, aI(0));
    return scratch;
  }
  return r;
}

// 並列の写し（2026-11-27）: 本当の番号 dst[i]（x0〜x7。fp なら v0〜v7）へ値 src[i] を（imm[i] なら定数 src[i]->imm を作る）。
// 値が x0〜x7・v0〜v7 にもあるので、写す先がまだ読んでいない元なら後回しにし、輪は x16・v30 で切る
void ir_par_move(int n, const int *dst, IrInst *const *src, const bool *imm, bool fp) {
  int sreg[16];
  bool done[16];
  int left = 0;
  for (int i = 0; i < n; i++) {
    sreg[i] = !imm[i] && src[i]->reg ? (fp ? src[i]->reg - 32 : ir_phys(src[i]->reg)) : -1;
    done[i] = sreg[i] == dst[i];
    left += !done[i];
  }
  while (left) {
    bool progress = false;
    for (int i = 0; i < n; i++) {
      if (done[i])
        continue;
      bool blocked = false;
      for (int j = 0; j < n && !blocked; j++)
        blocked = j != i && !done[j] && sreg[j] == dst[i];
      if (blocked)
        continue;
      AOp d = fp ? aF(dst[i], src[i]->fsz) : aX(dst[i]);
      if (sreg[i] >= 0) {
        E2(fp ? "fmov" : "mov", d, fp ? aF(sreg[i], src[i]->fsz) : aX(sreg[i]));
      } else if (imm[i]) {
        ir_mov_imm(d, src[i]->imm);
      } else {
        AOp v = fp ? ir_fsrcA(src[i], dst[i]) : ir_srcA(src[i], d);
        if (!ao_same(v, d))
          E2("mov", d, v);
      }
      done[i] = true;
      left--;
      progress = true;
    }
    if (progress)
      continue;
    // 輪: 写す先になっている元を 1 つ x16（v30）に逃がす
    int tmp = fp ? 30 : 16;
    for (int i = 0; i < n; i++) {
      if (done[i] || sreg[i] < 0)
        continue;
      bool is_dst = false;
      for (int j = 0; j < n; j++)
        is_dst |= !done[j] && dst[j] == sreg[i];
      if (!is_dst)
        continue;
      int r = sreg[i];
      E2(fp ? "fmov" : "mov", fp ? aF(tmp, 8) : aX(tmp), fp ? aF(r, 8) : aX(r));
      for (int j = 0; j < n; j++)
        if (!done[j] && sreg[j] == r)
          sreg[j] = tmp;
      break;
    }
  }
}

AOp ir_fsrcA(IrInst *v, int scratch) {
  if (v->reg)
    return aF(v->reg - 32, v->fsz);
  if (!v->spill)
    internal_error();
  AOp r = aF(scratch, v->fsz);
  E2("ldr", r, ir_fmem(v->spill, v->fsz, aX(16)));
  return r;
}

void ir_emit_extA(AOp d, AOp s, int size, bool sign) {
  if (sign) {
    E2(size == 1 ? "sxtb" : size == 2 ? "sxth" : "sxtw", d, aWof(s));
  } else if (size == 4) {
    E2("mov", aWof(d), aWof(s));
  } else {
    E2(size == 1 ? "uxtb" : "uxth", aWof(d), aWof(s));
  }
}

// ブロックのラベル（.L.ir.番号.ブロック）。長さを返す（snprintf を通さない。2026-11-16）
int ir_label(char *buf, IrBlock *bb) {
  memcpy(buf, ".L.ir.", 6);
  int n = 6 + ao_putd(buf + 6, ir_label_base);
  buf[n++] = '.';
  n += ao_putd(buf + n, bb->id);
  buf[n] = '\0';
  return n;
}

// 命令の並べ替え（sched_*.c）で動かさないもの: インラインアセンブリ、volatile・アトミックの読み書き
TLS bool ir_sched_on;    // ir_emit_fn が出力を取り込んでいる

static bool ir_sched_fixed(IrInst *in) {
  switch (in->op) {
  case IR_ASM: case IR_ASMOUT: case IR_CAS: case IR_XCHG: case IR_ALLOCA:
    return true;
  case IR_LOAD: case IR_STORE:
    return in->vol || in->acq;
  default:
    return false;
  }
}

void ir_emit_inst(IrInst *in, IrBlock *bb, IrBlock *next_bb) {
  ir_rec_line = in->line;
  ir_rec_file = in->file;
  ir_rec_vol = (in->op == IR_LOAD || in->op == IR_STORE) && (in->vol || in->acq);
  bool fixed = ir_sched_on && ir_sched_fixed(in);
  if (fixed)
    Printstn(SCH_FIXED_BEGIN);
  if (in->op == IR_ASM) {
    // インラインアセンブリの本体は output_file に直接書かれるので、書かせてから記録に移す
    ir_rec_on = false;
    ir_emit_inst1(in, bb, next_bb);
    ir_rec_take_side();
    ir_rec_on = true;
  } else {
    ir_emit_inst1(in, bb, next_bb);
  }
  if (fixed)
    Printstn(SCH_FIXED_END);
  ir_rec_vol = false;
}

// 並びの i 番目のブロックの終わりから落ちて着くブロック（間の、何も出さずに次へ落ちるだけのブロックは通る）
IrBlock *ir_fallthrough(int i) {
  int j = i + 1, end = i < ir_nmain ? ir_nmain : ir_norder;   // 出口をまたいでは落ちない
  while (j + 1 < end) {
    IrBlock *b = ir_order[j];
    if (!b->last || b->last->op != IR_BR || b->succ[0] != ir_order[j + 1])
      break;
    IrInst *in = b->first;
    while (in != b->last && ir_emits_nothing(in))
      in = in->next;
    if (in != b->last)
      break;
    j++;
  }
  return j < end ? ir_order[j] : NULL;
}

// 何も出さない命令（phi、同じレジスタへのコピー、使われないコピー、即値の定数）
bool ir_emits_nothing(IrInst *in) {
  switch (in->op) {
  case IR_PHI:
    return true;
  case IR_COPY: {
    IrInst *dst = in->b ? in->b : in;
    if (!dst->reg && !dst->spill)
      return true;
    if (dst->spill && in->a->spill == dst->spill)     // 同じ場所に逃がした（ir_coalesce.c）
      return true;
    return dst->reg && in->a->reg == dst->reg && !in->a->spill;
  }
  case IR_CONST: case IR_UNDEF: case IR_FCONST:
    return !in->reg && !in->spill;
  default:
    return false;
  }
}

// 中身が分岐だけのブロック（何も出さない命令はあってよい）をたどった先（輪でも 8 回で止める）
IrBlock *ir_thread(IrBlock *b) {
  // 途中でやめない（やめた先が、並びから外したブロックかもしれない。ir_drop_empty_blocks）。輪になっていれば、数で止まる
  for (int i = 0; i <= ir_nblocks && b->last && b->last->op == IR_BR; i++) {
    IrInst *in = b->first;
    while (in != b->last && ir_emits_nothing(in))
      in = in->next;
    if (in != b->last)
      break;
    b = b->succ[0];
  }
  return b;
}
