// 中間表現: 関数の出力（フレームの入口と出口、ブロックの並び）

#include "../ir_int.h"

TLS static int ir_save_ofs; // 退避したレジスタの場所（x29 からの負のオフセットの先頭）
TLS static size_t ir_side_len;

#define IR_SMALL_FRAME 496    // stp・ldp の前置・後置の即値は -512〜504


static void ir_emit_fn2(Obj *fn);

// 呼び出しになりうる命令がないか（葉の関数のフレームを省くため。ir_emit_fn）
static bool ir_is_leaf(void) {
  for (int i = 0; i < ir_norder; i++)
    for (IrInst *in = ir_order[i]->first; in; in = in->next)
      switch (in->op) {
      case IR_CALL: case IR_ASM: case IR_ASMOUT:      // IR_MEMCPY・IR_MEMZERO はどの大きさでも関数を呼ばない
      case IR_PARAM_STRUCT: case IR_ALLOCA:   // alloca は sp を動かす（戻るときに x29 から戻す）
        return false;
      case IR_FSQRT:
        if (!in->sqrt_nonneg)
          return false;  // 負の数では sqrt を呼ぶ
        break;
      default:
        break;
      }
  return !ir_rtn_ptr;
}

TLS static FILE *ir_rec_out;  // 記録の間の本当の出力先

// 記録をやめて、output_file を元に戻す（途中であきらめたとき・エラーで抜けたとき）
void ir_rec_abort(void) {
  ir_ntbz = 0;
  if (!ir_rec_out)
    return;
  ir_rec_on = false;
  if (output_file)
    fclose(output_file);
  free(ir_side_buf);
  ir_side_buf = NULL;
  output_file = ir_rec_out;
  ir_rec_out = NULL;
}

void ir_emit_fn(Obj *fn) {
  // 出力を記録にためる。記録にならずに output_file に書かれるもの（インラインアセンブリの本体）は、
  // 作業用の文字列に受けてから記録に移す（ir_emit_inst）
  FILE *out = output_file;
  ir_rec_out = out;
  ir_recs = ir_recs_keep;
  ir_caprecs = ir_capkeep;
  ir_nrecs = 0;
  ir_rtext = ir_rtext_end = NULL;
  ir_rpart = NULL;
  ir_rpart_len = ir_rpart_cap = 0;
  ir_side_buf = NULL;
  ir_side_len = 0;
  output_file = NULL;       // 開けなければ、ir_rec_abort は閉じない
  output_file = text_open(&ir_side_buf, &ir_side_len);
  ir_rec_on = true;
  ir_emit_fn2(fn);
  ir_rec_on = false;
  ir_rec_take_side();
  FILE *side = output_file;
  output_file = out;
  ir_rec_out = NULL;
  text_close(side);
  free(ir_side_buf);
  ir_side_buf = NULL;
  ir_pair_stores();
  ir_relax_tbz();
  ir_rec_write(out);
}

// 退避の要るレジスタの保存（restore なら復元）。同じ種類の隣どうしは stp・ldp で 2 つずつ（オフセットが
// -512〜504 のとき。2026-11-27。前は 1 つずつ str・ldr で、入口と出口の命令の 5% あまりがこれだった）
static void ir_save_regs(const int *save, int nsave, bool restore) {
  for (int i = 0; i < nsave; i++) {
    int ofs = ir_fofs(ir_save_ofs + 8 * i);
    char c = save[i] >= 32 ? 'd' : 'x';
    if (i + 1 < nsave && (save[i + 1] >= 32) == (save[i] >= 32) && ofs >= -512 && ofs + 8 <= 504) {
      E3(restore ? "ldp" : "stp", aR(c, save[i] % 32), aR(c, save[i + 1] % 32), aMem(aX(29), ofs));
      i++;
      continue;
    }
    E2(restore ? "ldr" : "str", aR(c, save[i] % 32), ir_memop(ofs, aX(29), 8, aX(16)));
  }
}

// 分岐の行き先になるブロック（IR_BR・IR_CBR の出力と同じ決め方）。ならないブロックのラベルは、
// 並べ替えの区切りにしない（SCH_FREE_LABEL の行を前に置く）
// どのブロックからも飛んでこず、前のブロックからも落ちてこないブロック（分岐を飛び越して先へ直接飛ぶように
// したので、使われなくなった分けた辺など）は出さない（2026-11-16。前は届かない b が残っていた）
static bool *ir_branch_targets(void) {
  bool *ref = ir_alloc(ir_nblocks);
  for (int i = 0; i < ir_norder; i++) {
    IrBlock *bb = ir_order[i], *next = ir_fallthrough(i);
    IrInst *t = bb->last;
    if (!t)
      continue;
    if (t->op == IR_BR) {
      if (bb->succ[0] != next && ir_thread(bb->succ[0]) != next)
        ref[ir_thread(bb->succ[0])->id] = true;
    } else if (t->op == IR_INDBR) {
      for (int k = 0; k < bb->nsucc; k++)
        ref[bb->succ[k]->id] = true;    // 番地で飛んでくる（間を飛ばさない）
    } else if (t->op == IR_SWTAB) {
      for (int k = 0; k < bb->nsucc; k++)
        ref[ir_thread(bb->succ[k])->id] = true;   // 表から飛んでくる
    } else if (t->op == IR_CBR) {
      IrBlock *tb = ir_thread(bb->succ[0]), *fb = ir_thread(bb->succ[1]);
      if (tb == next) {
        ref[fb->id] = true;
      } else {
        ref[tb->id] = true;
        if (fb != next)
          ref[fb->id] = true;
      }
    }
  }
  ir_mark_dispatch(ref);
  return ref;
}

// i 番目に出すブロックの終わりから、次に出すブロックへ落ちるか
static bool ir_falls_into_next(int i) {
  IrBlock *bb = ir_order[i], *next = ir_fallthrough(i);
  IrInst *t = bb->last;
  if (!t)
    return true;
  switch (t->op) {
  case IR_RET:
  case IR_INDBR:
  case IR_SWTAB:
  case IR_UNREACH:
    return false;
  case IR_BR:
    return bb->succ[0] == next || ir_thread(bb->succ[0]) == next;
  case IR_CBR:
    return ir_thread(bb->succ[0]) == next || ir_thread(bb->succ[1]) == next;
  default:
    return true;
  }
}

// 並べ替える範囲（ループの中のブロック）の始めと終わりの印
static void ir_mark_hot(bool hot) {
  if (hot == ir_sched_on)
    return;
  ir_rec_push(NULL, 0, hot ? IRR_HOT_BEGIN : IRR_HOT_END);
  ir_sched_on = hot;
}

static void ir_emit_label(IrBlock *bb) {
  char buf[STRBUF_SZ];
  int n = ir_label(buf, bb);
  buf[n++] = ':';
  if (ir_rpart_len || reg_analysis) {
    buf[n++] = '\n';
    emit_out("%.*s", n, buf);   // 行の途中に続ける（ふつうは来ない）
  } else {
    ir_rec_push(buf, n, IRR_LINE);
  }
  if (bb->jmp_id)
    Printfsn(".L.jmp.%" PRIi64 ":", bb->jmp_id);   // &&label の番地（goto *p の飛び先）
}

// 並びの i 番目が、小さなループの頭か（そこへ戻る分岐が IR_ALIGN_LOOP ブロックの内にある）。8 バイトの境目に置く（2026-12-28）:
// A53 は命令を 8 バイトずつ読むので、頭が境目からずれていると、同じ命令でも遅い（実機で strops 9%・sha 3%・divmod 2%。
// 前に出す命令の数が変わるたびに、関係のないループの速さが揺れていた）。16 バイトにしても変わらない
#define IR_ALIGN_LOOP 6
static bool ir_loop_head(int i) {
  for (int j = i; j < ir_norder && j < i + IR_ALIGN_LOOP; j++)
    for (int k = 0; k < ir_order[j]->nsucc; k++)
      if (ir_thread(ir_order[j]->succ[k]) == ir_order[i])
        return true;
  return false;
}

static void ir_emit_blocks(int from, int to) {
  bool *hot = opt_sched ? ir_hot_blocks() : NULL;
  bool *ref = ir_branch_targets();
  bool falls = !from;   // 前に出したブロックの終わりから落ちてくる
  for (int i = from; i < to; i++) {
    IrBlock *bb = ir_order[i];
    if (i > 0 && !falls && !ref[bb->id])
      continue;
    falls = ir_falls_into_next(i);
    ir_mark_hot((hot && hot[i]) || (opt_sched && ir_fp_block(bb)));
    if (ir_sched_on && !ref[bb->id])
      Printstn(SCH_FREE_LABEL);
    if (opt_sched && i > 0 && ref[bb->id] && ir_loop_head(i))
      Printstn(".p2align 3");
    ir_emit_label(bb);
    IrBlock *next_bb = ir_fallthrough(i);
    for (IrInst *in = bb->first; in; in = in->next)
      ir_emit_inst(in, bb, next_bb);
  }
  ir_mark_hot(false);
}

// フレームの土台（ir_fmem）。x29 から届かない所（-256 より先）があるときだけ
static void ir_setup_fbase(int frame) {
  ir_fbase_on = false;
  ir_fbase_frame = frame;
  ir_sp_adj = 0;
  if (frame <= 256 || ir_has_asm || ir_small_frame)
    return;
  if (!ir_has_alloca) {
    ir_fbase = aSP();
    ir_fbase_on = true;
  } else if (ir_reg_used[28]) {
    E2("mov", aX(28), aSP());
    ir_fbase = aX(28);
    ir_fbase_on = true;
  }
}

static void ir_emit_fn2(Obj *fn) {
  ir_rec_line = ir_rec_file = 0;
  // 入口: 退避するレジスタの場所を決めてからフレームを作る
  ir_fbase_on = false;
  ir_small_frame = 0;
  if (ir_has_alloca && !ir_has_asm)
    ir_reg_used[28] = true;   // フレームの土台にする（割り当てていない。ir_fmem）
  int nsave = 0;
  int save[32];
  for (int r = ir_has_asm ? 21 : 19; r <= 28; r++)
    if (ir_reg_used[r])
      save[nsave++] = r;
  for (int r = 40; r <= 47; r++)
    if (ir_reg_used[r])
      save[nsave++] = r;
  ir_frame = align_to(ir_frame, 8);
  ir_save_ofs = -(ir_frame + 8 * nsave);
  int frame = align_to(ir_frame + 8 * nsave, 16);

  // 葉の関数（呼び出しになりうる命令がなく、スタックの上の変数・逃がした値・退避するレジスタもない）は
  // フレームを作らない（GCC と同じ。2026-11-15）。x29 は呼び出し元のまま、x30 はそのまま戻り先
  bool leaf = !frame && !ir_has_asm && !ir_stk_params && ir_is_leaf();
  if (frame && frame + 16 <= IR_SMALL_FRAME && !ir_has_asm && !ir_has_alloca)
    ir_small_frame = frame + 16;
  if (!leaf) {
    E3("stp", aX(29), aX(30), aMemPre(aSP(), ir_small_frame ? -ir_small_frame : -16));
    E2("mov", aX(29), aSP());
  }
  if (frame && !ir_small_frame)
    ir_add_imm(aSP(), aSP(), -frame);
  if (ir_has_asm)
    E3("stp", aX(19), aX(20), aMem(aX(29), -16));
  ir_save_regs(save, nsave, false);
  ir_setup_fbase(frame);
  ir_ret_here = leaf || (ir_small_frame && !nsave);

  ir_emit_blocks(0, ir_nmain);

  Printfsn(".L.ir.%" PRIi64 ".rtn:", ir_label_base);
  ir_save_regs(save, nsave, true);
  if (ir_has_asm)
    E3("ldp", aX(19), aX(20), aMem(aX(29), -16));
  if (ir_small_frame) {
    E3("ldp", aX(29), aX(30), aMemPost(aSP(), ir_small_frame));
  } else if (!leaf) {
    if (frame || ir_has_alloca)
      E2("mov", aSP(), aX(29));
    E3("ldp", aX(29), aX(30), aMemPost(aSP(), 16));
  }
  E0("ret");
  if (ir_nmain < ir_norder)
    ir_emit_blocks(ir_nmain, ir_norder);    // 戻らない道
}
