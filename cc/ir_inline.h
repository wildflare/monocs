// 中間表現: どのファイルからも使う小さな関数（ターゲットに依存しないもの）。ir_int.h が読む
#pragma once

static inline void *ir_alloc(size_t sz) {
  void *p = ir_alloc_nz(sz);
  memset(p, 0, sz);
  return p;
}

static inline void ir_dup_range(int from, int to) {
  if (from >= to)
    return;
  ir_dup_rng = ir_grow(ir_dup_rng, &ir_capdup, ir_ndup + 2, sizeof(int));
  ir_dup_rng[ir_ndup++] = from;
  ir_dup_rng[ir_ndup++] = to;
}

static inline bool ir_is_dup(int id) {
  for (int i = 0; i < ir_ndup; i += 2)
    if (id >= ir_dup_rng[i] && id < ir_dup_rng[i + 1])
      return true;
  return false;
}

static inline IrInst *ir_resolve(IrInst *v) {
  while (v && v->repl)
    v = v->repl;
  return v;
}

static inline void ir_set_loc(Node *node) {
  if (opt_line_info && node->tok && node->tok->display_line_no) {
    ir_line_cur = node->tok->display_line_no;
    ir_file_cur = node->tok->display_file_no;
  }
}

static inline bool ir_is_term(IrInst *in) {
  return in && (in->op == IR_BR || in->op == IR_CBR || in->op == IR_RET || in->op == IR_UNREACH ||
                in->op == IR_INDBR || in->op == IR_SWTAB);
}

static inline void ir_add_pred(IrBlock *bb, IrBlock *pred) {
  bb->preds = ir_grow(bb->preds, &bb->cappreds, bb->npreds + 1, sizeof(IrBlock *));
  bb->preds[bb->npreds++] = pred;
}

static inline IrInst *ir_const(int64_t v) {
  IrInst *in = ir_new(IR_CONST);
  in->imm = v;
  return ir_emit(in);
}

static inline IrInst *ir_bin(IrOp op, IrInst *a, IrInst *b) {
  IrInst *in = ir_new(op);
  in->a = a;
  in->b = b;
  return ir_emit(in);
}

static inline IrInst *ir_un(IrOp op, IrInst *a) {
  IrInst *in = ir_new(op);
  in->a = a;
  return ir_emit(in);
}

static inline void ir_add_arg(IrInst *in, IrInst *v) {
  in->args = ir_grow(in->args, &in->capargs, in->nargs + 1, sizeof(IrInst *));
  in->args[in->nargs++] = v;
}

// _Atomic の整数・ポインタも値として扱う（読み出しは ldar。書き込みは構文解析で ND_EXCH・ND_CAS になる。
// 変数は SSA にしない: ir_collect_vars）
static inline bool ir_scalar_ty(Type *ty) {
  if (ty->kind == TY_PTR || ty->kind == TY_NULLPTR)    // nullptr_t（C23）は値が 0 のポインタ
    return true;
  return is_integer(ty) && ty->kind != TY_BITINT && ty->size <= 8;
}

static inline bool ir_fp_ty(Type *ty) {
  return ty && (ty->kind == TY_FLOAT || ty->kind == TY_DOUBLE) && !(ty->qual & Q_ATOMIC);
}

// 中間表現の値として扱える型（整数・ポインタ、float・double）
static inline bool ir_value_ty(Type *ty) {
  return ir_scalar_ty(ty) || ir_fp_ty(ty);
}

static inline void ir_set_class(IrInst *in, Type *ty) {
  if (ir_fp_ty(ty)) {
    in->fp = true;
    in->fsz = ty->size;
  }
}

static inline bool ir_aggregate_ty(Type *ty) {
  return ty->kind == TY_ARRAY || ty->kind == TY_STRUCT || ty->kind == TY_UNION || ty->kind == TY_FUNC;
}

static inline bool ir_is_signed(Type *ty) {
  return ty->kind != TY_PTR && ty->kind != TY_BOOL && !ty->is_unsigned;
}

static inline bool ir_is_ssa_var(Obj *var) {
  return ir_set_has(&ir_ssa_vars, var);
}

static inline bool ir_struct_ty(Type *ty) {
  return ty->kind == TY_STRUCT || ty->kind == TY_UNION;
}

static inline IrInst *ir_memcpy(IrInst *dst, IrInst *src, int64_t size) {
  IrInst *in = ir_new(IR_MEMCPY);
  in->a = dst;
  in->b = src;
  in->imm = size;
  return ir_emit(in);
}

static inline IrInst *ir_laddr(int ofs) {
  IrInst *in = ir_new(IR_LADDR);
  in->imm = ofs;
  return ir_emit(in);
}

// 8 バイトの語に分けて扱う構造体（2026-11-21。SROA）: 大きさが 8 の倍数で 32 バイトまで、境界が 4 以上（2026-12-22
// から {int, int} なども。IR_MEMCPY も 8 バイトずつ写すので、番地のそろい方は同じ）。
// 代入・0 での初期化・レジスタでの受け渡しを 8 バイトずつの読み書きにし、局所変数を値にできるようにする
// （ir_mem2reg）
static inline bool ir_word_struct(Type *ty) {
  return ty->size > 0 && ty->size % 8 == 0 && ty->size <= 32 && ty->align >= 4;
}

// 構造体を分ける部品の型（分けられなければ NULL）: float・double だけの 4 個までの構造体（HFA。{x, y, z} など）は
// メンバーごと（2026-12-22）、ほかは 8 バイトの語
static inline Type *ir_piece_ty(Type *ty) {
  ArgInfo ai = gen_classify(ty);
  if (ai.cls == AC_HFA && ai.elem_sz <= 8)
    return ai.elem_sz == 4 ? ty_float : ty_double;
  return ir_word_struct(ty) ? ty_ulong : NULL;
}

// レジスタで渡す・返す構造体で、部品に分けられるもの（語なら 16 バイトまで）。部品の型か NULL
static inline Type *ir_reg_piece_ty(Type *ty) {
  if (!ir_struct_ty(ty))
    return NULL;
  Type *pt = ir_piece_ty(ty);
  return pt == ty_ulong && (ty->size > 16 || gen_classify(ty).cls != AC_GP) ? NULL : pt;
}

static inline IrInst *ir_load_piece(IrInst *addr, int64_t k, Type *pt) {
  IrInst *v = ir_load(k ? ir_bin(IR_ADD, addr, ir_const(k)) : addr, pt);
  v->tbaa = 0;
  return v;
}

static inline void ir_store_piece(IrInst *addr, int64_t k, IrInst *v, Type *pt) {
  ir_store(k ? ir_bin(IR_ADD, addr, ir_const(k)) : addr, v, pt)->tbaa = 0;
}

// 構造体を写す（代入、インライン展開の引数・戻り値。2026-11-21）。部品に分けられるものは、部品ごとの読み書きに
// する（IR_MEMCPY は呼び出しと同じ扱いで、知っている中身を捨て・ループの外に出す最適化を止めるため）。
// 型の組は 0（何とでも重なる。構造体の中身はどの型で書かれたかわからない）
static inline void ir_copy_struct(IrInst *dst, IrInst *src, Type *ty) {
  Type *pt = ir_piece_ty(ty);
  if (!pt) {
    ir_memcpy(dst, src, ty->size)->vol = (ty->qual & (Q_VOLATILE | Q_ATOMIC)) != 0;
    return;
  }
  for (int64_t k = 0; k < ty->size; k += pt->size)
    ir_store_piece(dst, k, ir_load_piece(src, k, pt), pt);
}

static inline bool ir_is_ssa_node(Node *node) {
  return node->kind == ND_VAR && node->m.var->kind == OBJ_LOCAL && ir_is_ssa_var(node->m.var);
}

// 境界にそろったビットフィールド（格納単位を読み書きする。今までのコード生成と同じ単位）
static inline bool ir_is_bitfield(Node *node) {
  return node->kind == ND_MEMBER && node->m.member->is_bitfield;
}

static inline IrInst *ir_bitfield_unit_addr(Node *node) {
  IrInst *base = ir_addr(node->m.lhs);
  if (!node->m.member->offset)
    return base;
  return ir_bin(IR_ADD, base, ir_const(node->m.member->offset));
}

static inline IrInst *ir_fconst(uint64_t bits, int fsz) {
  IrInst *in = ir_new(IR_FCONST);
  in->imm = (int64_t)bits;
  in->fp = true;
  in->fsz = fsz;
  return ir_emit(in);
}

static inline IrInst *ir_fcmp(IrInst *a, IrInst *b, int cond) {
  IrInst *in = ir_bin(IR_FCMP, a, b);
  in->cond = cond;
  return in;
}

static inline IrInst *ir_fzero(int fsz) {
  return ir_fconst(0, fsz);
}

static inline void ir_push_loop(Node *node, IrBlock *brk, IrBlock *cont) {
  ir_loops = ir_grow(ir_loops, &ir_caploops, ir_nloops + 1, sizeof(IrLoop));
  ir_loops[ir_nloops++] = (IrLoop){node, brk, cont};
}

static inline void ir_mark_reachable(IrBlock *bb) {
  if (bb->reachable)
    return;
  bb->reachable = true;
  for (int i = 0; i < bb->nsucc; i++)
    ir_mark_reachable(bb->succ[i]);
}

static inline void ir_resolve_operands(IrInst *in) {
  in->a = ir_resolve(in->a);
  in->b = ir_resolve(in->b);
  in->c = ir_resolve(in->c);    // 積和の足す側（作る間に、自明な合流が置き換わる。2026-12-23）
  for (int i = 0; i < in->nargs; i++)
    in->args[i] = ir_resolve(in->args[i]);
}

static inline IrInst *ir_const_before(IrInst *pos, int64_t c) {
  IrInst *k = ir_new(IR_CONST);
  k->imm = c;
  ir_insert_before(pos, k);
  return k;
}

static inline bool ir_same_expr(IrInst *x, IrInst *y) {
  return x->op == y->op && x->a == y->a && x->b == y->b && x->c == y->c && x->imm == y->imm && x->size == y->size &&
         x->sign == y->sign && x->cond == y->cond && x->sym == y->sym && x->fsz == y->fsz &&
         x->wform == y->wform && x->nsw == y->nsw;
}

// 32 ビットの値として比べられるか。w レジスタで比べた結果が x レジスタで比べた結果と同じになるのは:
// 両方が符号拡張した 32 ビット（符号つき・符号なしのどちらの比較でも順序が変わらない）、
// または両方がゼロ拡張した 32 ビットで、等しいかの比較か符号なしの比較のとき
static inline bool ir_cmp_w(IrInst *in) {
  if (ir_fits(in->a, 32, true) && ir_fits(in->b, 32, true))
    return true;
  bool usig = in->cond == CC_EQ || in->cond == CC_NE || in->cond == CC_LO || in->cond == CC_LS ||
              in->cond == CC_HI || in->cond == CC_HS;
  return usig && ir_fits(in->a, 32, false) && ir_fits(in->b, 32, false);
}

static inline bool ir_licm_outside(IrInst *v, bool *in_loop) {
  return !v || !in_loop[v->bb->id];
}

static inline void ir_dfs_order(IrBlock *bb, bool *seen) {
  seen[bb->id] = true;
  for (int i = bb->nsucc - 1; i >= 0; i--)
    if (!seen[bb->succ[i]->id])
      ir_dfs_order(bb->succ[i], seen);
  ir_order[ir_norder++] = bb; // 帰りがけ順（あとで逆にする）
}

// いちばん下の 1 のビットの位置（m は 0 でない。de Bruijn の数を掛けて表を引く。slimcc には __builtin_ctzll がない）
static inline int ir_ctz(uint64_t m) {
  static const uint8_t tab[64] = {0, 1, 48, 2, 57, 49, 28, 3, 61, 58, 50, 42, 38, 29, 17, 4, 62, 55, 59, 36, 53, 51, 43, 22, 45, 39, 33, 30, 24, 18, 12, 5, 63, 47, 56, 27, 60, 41, 37, 16, 54, 35, 52, 21, 44, 32, 23, 11, 46, 26, 40, 15, 34, 20, 31, 10, 25, 14, 19, 9, 13, 8, 7, 6};
  return tab[((m & -m) * 0x03f79d71b4cb0a89ULL) >> 58];
}

static inline int ir_cmp_start(const void *x, const void *y) {
  IrInst *a = *(IrInst **)x, *b = *(IrInst **)y;
  if (a->start != b->start)
    return a->start < b->start ? -1 : 1;
  return a->id < b->id ? -1 : a->id > b->id;
}

static inline int ir_new_spill(IrInst *v) {
  int sz = v->fp && v->fsz == VEC_FSZ ? VEC_FSZ : 8;
  ir_frame = align_to(ir_frame + sz, sz);
  return -ir_frame;
}
