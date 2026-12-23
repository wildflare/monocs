// 中間表現: 関数 1 つを作って、最適化して、出力する流れ

#include "ir_int.h"

static bool ir_gen_fn_body(Obj *fn);

static void ir_optimize(void) {
  // 3 回まで。1 回まわして中間表現が変わらなければ、次の回も同じ結果なので止める（2026-11-15。出力は
  // 変わらない。ほとんどの関数は 2 回目で変わらなくなる）
  uint64_t prev = 0;
  for (int round = 0; round < 3; round++) {
    ir_simplify_all();
    ir_mark_sqrt();
    // 支配木を変えるのは、この回の中ではブロックの形を変える ir_fold_branches だけ（2 回目からは、変えたときだけ
    // 作り直す。2026-11-27）
    if (ir_fold_branches() || round == 0)
      ir_dominators();
    ir_cse();
    ir_dce();
    ir_div_const();
    uint64_t fp = ir_fingerprint();
    if (round > 0 && fp == prev)
      break;
    prev = fp;
  }
  if (ir_mem2reg()) {
    // 値にした読み出しの先をもう 1 回（ブロックの形は変わらないので、支配木はそのまま使える）
    ir_simplify_all();
    ir_mark_sqrt();     // 構造体のメンバーが同じ値とわかった後で（v.x * v.x + … の平方根。2026-12-22）
    ir_div_const();
    ir_dce();
  }
  if (ir_sink_literals()) { // *p = (T){...} をスタックに組み立てない（2026-12-23）
    ir_simplify_all();
    ir_dce();
  }
  ir_fold_addresses();
  ir_load_elim();
  if (ir_cse_fp())          // 読み出しをまとめて同じ値とわかった計算も
    ir_fixup();
  ir_dce();
  ir_fuse_fma();
  if (ir_rotate_mem_loops())    // while (*p) など（2026-12-23）
    ir_dce();
  ir_mark_muladd();
  ir_sr_changed = false;
  ir_licm();   // 命令を動かすだけで、作りも消しもせず、使われる数も変えない（ので、この後の ir_dce は要らない。2026-11-27）
  if (ir_sr_changed)   // 強度の削減で使われなくなった掛け算
    ir_dce();
  if (ir_ccmp_chain()) {    // a && b の比べを ccmp で続ける（2026-11-27）
    ir_dominators();
    ir_dce();
  }
  if (ir_if_convert()) {    // 分岐を csel に（2026-11-26）
    ir_dominators();
    ir_dce();
  }
  if (ir_load_pre())        // 選んだ番地を読み直さない（2026-12-22）
    ir_dce();
}

// 関数を新しいコード生成で出力する。扱えなければ何も出力せずに false
bool ir_gen_fn(Obj *fn) {
  ir_cur_fn = fn->name;
  if (!opt_ir || opt_g || fn->is_naked || fn->ty->is_variadic || fn->dealloc_vla)
    return false;
  ir_nblocks = 0;
  ir_nvals = 0;
  ir_ndup = 0;
  ir_dup_rng = NULL;
  ir_capdup = 0;
  ir_nloops = 0;
  ir_nslots = 0;
  ir_slot_gen++;
  ir_has_fsqrt = false;
  ir_has_div = false;
  ir_div_extra = 0;
  ir_frame = 0;
  ir_fn = fn;
  ir_null_val = NULL;
  ir_blocks = NULL;
  ir_capblocks = 0;
  ir_loops = NULL;
  ir_caploops = 0;
  ir_slots = NULL;
  ir_capslots = 0;
  ir_labels = NULL;
  ir_nlabels = ir_caplabels = 0;
  ir_ninlines = 0;
  ir_inlined = NULL;
  ir_ninlined = ir_capinlined = 0;
  memset(ir_reg_used, 0, sizeof(ir_reg_used));

  if (setjmp(ir_bail)) {
    ir_rec_abort();
    if (getenv("SLIMCC_IR_WHY"))
      fprintf(stderr, "ir: %s: line %d\n", fn->name, ir_bail_line);
    ir_free_all();
    return false;
  }
  return ir_gen_fn_body(fn);
}

// スタックで渡された引数の場所を決める（扱えない引数があれば、あきらめる）
static void ir_place_params(Obj *fn) {
  int gp = 0, fp = 0;
  calling_convention(fn->ty->param_list, &gp, &fp);
  ir_stk_params = false;
  for (Obj *p = fn->ty->param_list; p; p = p->param_next) {
    if (p->is_zero_sized_arg || (!ir_value_ty(p->ty) && !ir_struct_ty(p->ty)))
      ir_unsupported();
    // スタックで渡されたもの（2026-11-21。前は関数ごと今までのコード生成だった）: 呼び出し元の sp（= x29 + 16）
    // からの stack_offset にある。値・構造体はその場所を変数の場所にする（AAPCS64 では呼ばれた側が書き換えて
    // よい）。参照渡しのポインタがスタックにあるときは、入口で読んでから写す（下）。フレームは省かない
    if (p->pass_by_stack || p->arg_reg < 0) {
      ir_stk_params = true;
      if (p->pass_by_stack)
        ir_slot_at(p, 16 + p->stack_offset);
    }
  }
}

// 本体を 1 回たどって、SSA にできない変数などを調べる
static void ir_scan_fn(Obj *fn) {
  IrSet pinned = {0};
  ir_has_asm = false;
  ir_has_alloca = ir_has_ld4 = ir_contract_early = false;
  ir_has_labelval = false;
  ir_dispatch = NULL;
  ir_lbl_lists = NULL;
  ir_nlbl_lists = ir_caplbl_lists = 0;
  ir_scan_addr(fn->body, &pinned);
  // &&label・goto *p があれば、ラベルに .L.jmp の番号を付ける（今までのコード生成と同じ name_labels。関数の
  // 中の静的な表（QuickJS の dispatch_table）の &&label も .L.jmp.N を指す）
  ir_lbl_lo = ir_lbl_hi = 0;
  if (ir_has_labelval) {
    ir_lbl_lo = count();
    for (int i = 0; i < ir_nlbl_lists; i++)
      name_labels(ir_lbl_lists[i]);
    ir_lbl_hi = count();
  }
  if (ir_has_asm)
    ir_frame = 16; // [x29 - 16] に x19、[x29 - 8] に x20
  for (Obj *p = fn->ty->param_list; p; p = p->param_next)
    if (ir_struct_ty(p->ty))
      ir_set_add(&pinned, p);
  ir_collect_vars(fn->ty->scopes, &pinned);
}

// レジスタで渡された引数 1 つを受け取る（後のコピーなどで壊さないように、先に全部）。構造体は部品ごとに v[0]〜v[3]
static void ir_receive_param(Obj *p, IrInst **v) {
  if (p->pass_by_stack || p->arg_reg < 0)
    return;     // スタックのもの（下の 2 つ目の繰り返しで）
  Type *pt = p->pass_by_ref ? NULL : ir_reg_piece_ty(p->ty);
  if (pt) {
    // 部品に分けて受け取り、2 つ目の繰り返しで局所変数の場所に書く（SROA。2026-11-21）
    for (int k = 0; k * pt->size < p->ty->size; k++) {
      IrInst *in = ir_new(IR_PARAM);
      in->imm = p->arg_reg + k;
      ir_set_class(in, pt);
      ir_emit(in);
      v[k] = in;
    }
    return;
  }
  if (ir_struct_ty(p->ty) && !p->pass_by_ref) {
    // レジスタで渡された構造体は、その場でメモリに書く（使うのは x16・x17 だけ）
    ArgInfo ai = gen_classify(p->ty);
    if (ai.cls != AC_GP && ai.cls != AC_HFA)
      ir_unsupported();
    IrInst *in = ir_new(IR_PARAM_STRUCT);
    in->imm = p->arg_reg;
    in->ty = p->ty;
    in->rtn_slot = ir_slot(p);
    ir_emit(in);
    return;
  }
  IrInst *in = ir_new(IR_PARAM);
  in->imm = p->arg_reg;
  if (!p->pass_by_ref)
    ir_set_class(in, p->ty);
  ir_emit(in);
  *v = in;
}

// 受け取った引数を、変数の値か場所に入れる
static void ir_store_param(Obj *p, IrInst **parts) {
  IrInst *v = parts[0];
  if (p->pass_by_ref && p->arg_reg < 0)
    v = ir_load(ir_laddr(16 + p->stack_offset), ty_ulong);   // スタックにある、コピーのアドレス
  if (p->pass_by_stack) {
    // スタックの場所がそのまま変数の場所（ir_slot_at）。SSA の変数なら読んで値にする
    if (!ir_struct_ty(p->ty) && ir_is_ssa_var(p))
      ir_write_var(p, ir_cur, ir_normalize(ir_load(ir_laddr(ir_slot(p)), p->ty), p->ty));
    return;
  }
  Type *pt = p->pass_by_ref ? NULL : ir_reg_piece_ty(p->ty);
  if (pt) {
    IrInst *addr = ir_laddr(ir_slot(p));
    for (int k = 0; k * pt->size < p->ty->size; k++)
      ir_store_piece(addr, k * pt->size, parts[k], pt);
    return;
  }
  if (ir_struct_ty(p->ty)) {
    if (p->pass_by_ref)
      ir_memcpy(ir_laddr(ir_slot(p)), v, p->ty->size); // 呼び出し元のコピーから写す
    return;
  }
  v = ir_normalize(v, p->ty);
  if (ir_is_ssa_var(p)) {
    ir_write_var(p, ir_cur, v);
  } else {
    IrInst *addr = ir_new(IR_LADDR);
    addr->imm = ir_slot(p);
    ir_emit(addr);
    ir_store(addr, v, p->ty);
  }
}

static void ir_params(Obj *fn) {
  // x8（大きな構造体の戻り値の領域）
  Type *rty = fn->ty->return_ty;
  ir_rtn_ptr = NULL;
  if (ir_struct_ty(rty) && is_mem_rtn(rty)) {
    ir_rtn_ptr = ir_new(IR_PARAM);
    ir_rtn_ptr->imm = 8;
    ir_emit(ir_rtn_ptr);
  }
  int nparams = 0;
  for (Obj *p = fn->ty->param_list; p; p = p->param_next)
    nparams++;
  IrInst **pv = ir_alloc(sizeof(IrInst *) * 4 * (nparams + 1));   // 引数ごとに 4 つ（構造体の部品）
  int i = 0;
  for (Obj *p = fn->ty->param_list; p; p = p->param_next, i++)
    ir_receive_param(p, &pv[i * 4]);
  i = 0;
  for (Obj *p = fn->ty->param_list; p; p = p->param_next, i++)
    ir_store_param(p, &pv[i * 4]);
}

// 条件が頭にあるループ（while (*p) など。メモリを読む条件は反転しない）の頭を、ループの終わりに置く（2026-12-23）:
//   頭: 条件で外へ; 本体…; b 頭   →   b 頭; 本体…; 頭: 条件で本体へ
// 命令は増やさず、1 周ごとの b が 1 つ減る。入るときに b が 1 つ増えるが、外へ出る分岐が落ちるだけになるので、
// 1 周もしなくても、飛ぶ数は変わらない
#define ROTATE_MAX 400

static void ir_rotate_loops(void) {
  int *pos = ir_alloc(sizeof(int) * ir_nblocks);
  int *latch = ir_alloc(sizeof(int) * ir_nblocks);    // 頭の番号 → 戻ってくるブロックのうち、いちばん後ろの位置
  for (int i = 0; i < ir_norder; i++)
    pos[ir_order[i]->id] = i;
  bool any = false;
  for (int i = 0; i < ir_norder; i++)
    for (int k = 0; k < ir_order[i]->nsucc; k++) {
      int id = ir_order[i]->succ[k]->id;
      if (pos[id] > 0 && pos[id] < i)
        latch[id] = i, any = true;
    }
  if (!any)
    return;
  for (int h = ir_norder - 1; h > 0; h--) {     // 内側（後ろ）から。動かすのは h より後ろだけ
    IrBlock *H = ir_order[h];
    int t = latch[H->id];
    if (!t || t - h > ROTATE_MAX || H->last->op != IR_CBR || ir_order[t]->last->op != IR_BR)
      continue;
    int a = pos[H->succ[0]->id], b = pos[H->succ[1]->id];
    if (!((a == h + 1 && b > t) || (b == h + 1 && a > t)))
      continue;
    memmove(&ir_order[h], &ir_order[h + 1], sizeof(IrBlock *) * (t - h));
    ir_order[t] = H;
    for (int i = h; i <= t; i++)
      pos[ir_order[i]->id] = i;
  }
}

// ループの途中に挟まった、ループの外のブロック（if (見つかった) { …; break; } の中など）を、ループの後ろへ移す（2026-12-23）。
// 挟まっていると、1 周ごとに飛び越す分岐が 1 つ増える（連結リストを探すループなど）
static void ir_move_exits(void) {
  int *pos = ir_alloc(sizeof(int) * ir_nblocks), *latch = ir_alloc(sizeof(int) * ir_nblocks);
  int *mark = ir_alloc(sizeof(int) * ir_nblocks);     // ループの中のブロックに、頭の番号 + 1
  for (int i = 0; i < ir_norder; i++)
    pos[ir_order[i]->id] = i;
  bool any = false;
  for (int i = 0; i < ir_norder; i++)
    for (int k = 0; k < ir_order[i]->nsucc; k++) {
      int id = ir_order[i]->succ[k]->id;
      if (pos[id] > 0 && pos[id] < i)
        latch[id] = i, any = true;
    }
  if (!any)
    return;
  IrBlock **work = ir_alloc(sizeof(IrBlock *) * (ROTATE_MAX + 2)), **out = ir_alloc(sizeof(IrBlock *) * (ROTATE_MAX + 2));
  for (int h = ir_norder - 1; h > 0; h--) {     // 内側（後ろ）から
    IrBlock *H = ir_order[h];
    int t = latch[H->id], n = 0;
    if (!t || t - h > ROTATE_MAX)
      continue;
    t = 0;
    for (int p = 0; p < H->npreds; p++)         // 中のループの並べ替えで動いているので、位置を取り直す
      if (pos[H->preds[p]->id] > t)
        t = pos[H->preds[p]->id];
    if (t <= h || t - h > ROTATE_MAX)
      continue;
    // 戻ってくるブロックから前任をさかのぼって、頭まで
    mark[H->id] = H->id + 1;
    bool ok = true;
    for (int p = 0; p < H->npreds; p++)
      if (pos[H->preds[p]->id] > h && mark[H->preds[p]->id] != H->id + 1) {
        mark[H->preds[p]->id] = H->id + 1;
        work[n++] = H->preds[p];
      }
    for (int i = 0; i < n && ok; i++)
      for (int p = 0; p < work[i]->npreds; p++) {
        IrBlock *q = work[i]->preds[p];
        if (mark[q->id] == H->id + 1)
          continue;
        if (pos[q->id] < h || pos[q->id] > t) {
          ok = false;       // 途中から入れるループ・並びからはみ出したもの
          break;
        }
        mark[q->id] = H->id + 1;
        work[n++] = q;
      }
    if (!ok || n + 1 == t - h + 1)
      continue;
    int k = h, no = 0;
    for (int i = h; i <= t; i++)
      if (mark[ir_order[i]->id] == H->id + 1)
        ir_order[k++] = ir_order[i];
      else
        out[no++] = ir_order[i];
    memcpy(ir_order + k, out, sizeof(IrBlock *) * no);
    for (int i = h; i <= t; i++)
      pos[ir_order[i]->id] = i;
  }
}

// ir_order（ブロックの並び）と ir_vals（番号 → 値）を作る
static void ir_make_order(void) {
  // ブロックの並び（深さ優先の帰りがけ順の逆）
  ir_order = ir_alloc(sizeof(IrBlock *) * ir_nblocks);
  ir_norder = 0;
  bool *seen = ir_alloc(ir_nblocks);
  ir_dfs_order(ir_blocks[0], seen);
  for (int i = 0; i < ir_norder / 2; i++) {
    IrBlock *t = ir_order[i];
    ir_order[i] = ir_order[ir_norder - 1 - i];
    ir_order[ir_norder - 1 - i] = t;
  }
  ir_move_exits();
  ir_rotate_loops();

  ir_vals = ir_alloc(sizeof(IrInst *) * (ir_nvals + 1));
  for (int i = 0; i < ir_norder; i++)
    for (IrInst *in = ir_order[i]->first; in; in = in->next)
      ir_vals[in->id] = in;
}

// 命令の中に書ける定数を、使う数から除く（どこからも使われなければ、レジスタを割り当てない）
static void ir_drop_imm_uses(void) {
  // 即値としてだけ使う定数は、値を作らない
  for (int i = 0; i < ir_norder; i++)
    for (IrInst *in = ir_order[i]->first; in; in = in->next)
      if (in->b && ir_imm_operand(in, in->b))
        in->b->uses--;
  // 呼び出しの引数の整数の定数は、x0〜x7（スタックなら x16）に直接作る（ir_arg_const。2026-11-27。前は
  // ほかのレジスタに作ってから mov していた）。引数にだけ使う定数には、レジスタを割り当てない
  for (int i = 0; i < ir_norder; i++)
    for (IrInst *in = ir_order[i]->first; in; in = in->next)
      if (in->op == IR_CALL)
        for (int k = 0; k < in->nargs; k++)
          if (ir_arg_const(in, k))
            in->args[k]->uses--;
}

// インラインアセンブリのある関数を、ほかの関数の中に展開してよいか（2026-12-23。システムレジスタの読み書きなどの、1〜2 命令の
// static の関数。前はいつも呼び出していて、ロックの出し入れの時間の約 1/3 が呼び出しだった）。フレームの形・戻り番地に
// 頼るもの、ラベルやディレクティブのあるもの（2 か所に出せない）は展開しない
#define IR_ASM_INLINE_MAX 2     // 命令の数
static bool ir_asm_inlinable(Obj *fn) {
  if (!fn->is_static)
    return false;
  for (int i = 0; i < ir_norder; i++)
    for (IrInst *in = ir_order[i]->first; in; in = in->next) {
      if (in->op != IR_ASM)
        continue;
      const char *s = in->asm_node->gasm.str_tok->str;
      int n = 1;
      for (const char *p = s; *p; p++)
        n += (*p == '\n' || *p == ';') && p[1];
      static const char *const bad[] = {"sp", "x29", "x30", "w29", "w30", "lr", "fp", "x19", "x20", "%=", ":", "\"", "ret", "eret"};
      for (int k = 0; k < (int)(sizeof(bad) / sizeof(*bad)); k++)
        if (strstr(s, bad[k]))
          return false;
      while (*s == ' ' || *s == '\t')
        s++;
      if (*s == '.' || strstr(s, "\n.") || strstr(s, "\t.") || strstr(s, " .") || n > IR_ASM_INLINE_MAX)
        return false;
    }
  return true;
}

// ほかの関数の中に展開してよいか、大きさを覚える
static void ir_set_inline_info(Obj *fn) {
  // インライン展開してよいか、大きさ（最適化した後の命令の数。ループの反転・展開で 2 か所目以降に出した
  // ものは数えない（ir_is_dup））
  int size = 0;
  for (int i = 0; i < ir_norder; i++)
    for (IrInst *in = ir_order[i]->first; in; in = in->next)
      if (in->op != IR_PHI && in->op != IR_PARAM && in->op != IR_COPY && !ir_is_dup(in->id))
        size++;
  fn->ir_simple = fn->ir_leaf = true;
  for (int i = 0; i < ir_norder && fn->ir_leaf; i++) {
    for (int k = 0; k < ir_order[i]->nsucc; k++)
      if (ir_order[i]->succ[k]->rpo <= ir_order[i]->rpo)
        fn->ir_simple = false;      // 戻りの辺
    for (IrInst *in = ir_order[i]->first; in; in = in->next)
      if (in->op == IR_CALL)
        fn->ir_simple = fn->ir_leaf = false;
  }
  fn->ir_size = size = MAX(size - ir_div_extra, 0);   // 定数の割り算は 1 つと数える（前と同じ関数を展開する）
  // alloca は呼び出し元に残るので展開しない。構造体の引数・戻り値（16 バイトまでのレジスタで返すもの）は
  // 写して展開する（2026-11-21。QuickJS の JSValue を受け渡しする JS_DupValue など）
  bool inl = (!ir_has_asm || ir_asm_inlinable(fn)) && !ir_has_alloca && !ir_has_labelval && !ir_rtn_ptr;
  for (Obj *p = fn->ty->param_list; p; p = p->param_next)
    if (!ir_value_ty(p->ty) && !ir_struct_ty(p->ty))
      inl = false;
  fn->ir_inlinable = inl;
  if (inl && size <= IR_INLINE_SIZE_ALWAYS)
    ast_arena_keep = true; // この関数の AST を残す（後の関数で展開する）
}

// ir_gen_fn の本体（setjmp を呼ぶ関数は中間表現にならず今までのコード生成になるので、setjmp の外に分けた）
static bool ir_gen_fn_body(Obj *fn) {
  ir_line_cur = ir_file_cur = 0;    // 前の関数の位置を持ち越さない
  Type *rty = fn->ty->return_ty;
  if (rty->kind != TY_VOID && !ir_value_ty(rty) && !ir_struct_ty(rty))
    ir_unsupported();
  ir_place_params(fn);
  ir_scan_fn(fn);

  IrBlock *entry = ir_new_block();
  entry->sealed = true;
  ir_cur = entry;
  ir_params(fn);
  ir_stmt(fn->body);
  if (ir_has_labelval)
    ir_finish_dispatch();
  for (int i = 0; i < ir_nlabels; i++)
    ir_seal(ir_labels[i].bb);
  if (!ir_is_term(ir_cur->last)) {
    IrInst *ret = ir_new(IR_RET);
    if (!strcmp(fn->name, "main") && rty->kind != TY_VOID)
      ret->a = ir_const(0);
    ir_emit(ret);
  }

  ir_cleanup();
  ir_merge_blocks();
  ir_optimize();
  if (ir_merge_blocks())
    ir_dominators();
  if (opt_sched)
    ir_hoist_joins();
  ir_mark_low32();
  ir_fold_shifted();
  ir_out_of_ssa();
  ir_count_uses();
  ir_make_order();
  if (opt_sched)
    ir_presched();    // 浮動小数点のループを、レジスタを割り当てる前に並べ替える（2026-12-23）
  ir_fused = ir_alloc(ir_nvals + 1);
  ir_mark_fused();
  ir_drop_imm_uses();

  ir_liveness();
  ir_intervals();
  ir_linear_scan();
  ir_keep_fp_args();
  ir_hoist_edge_copies();
  ir_place_edge_copies();
  ir_drop_empty_blocks();
  ir_set_inline_info(fn);

  ir_label_base = count();
  codegen_fn = fn; // get_symbol が参照した記号を記録する（static の関数や文字列リテラルを出力するため）
  // 文字列リテラルなどの static の局所変数を持つ関数を展開したときは、その関数も参照したことにする
  // （それらはその関数と一緒に出力されるため。持たない関数は、ほかから呼ばれなければ出力しない）
  for (int i = 0; i < ir_ninlined; i++)
    if (ir_inlined[i]->static_lvars)
      gen_symbol(ir_inlined[i]);
  ir_emit_fn(fn);
  ir_free_all();
  return true;
}
