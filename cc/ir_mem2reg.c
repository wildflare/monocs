// 中間表現: アドレスの漏れない局所変数の場所を SSA の値に

#include "ir_int.h"

// 局所変数の場所を値にする（mem2reg。SROA の 2 段目。2026-11-21）: アドレスが、定数のオフセットの読み書き
// （と定数を足す計算）にしか使われない場所（構造体の局所変数・戻り値の領域・インライン展開の引数）を、8 バイトの
// 塊ごとの変数として SSA にする（Braun らの方法を、ブロックを逆後順にたどってやり直す: 前任がすべて済んだブロック
// から封じる）。1・2・4 バイトの読み書き（JSValue の u.int32 など）は、塊の値のシフトと切り詰め・合成で表す。
// 塊は 8 バイトまでで、その場所のいちばん大きな読み書きの大きさにする（2026-12-25。4 バイトの変数の上半分を持ち回らない）。
// 読み書きがどれも同じ大きさの浮動小数点なら、そのメンバーごとの変数にする（{float x, y, z} など。2026-12-22）。
// 同じ大きさの整数の読み書きが混ざっていてもよい（memcpy・共用体での読み替え。IR_F2B・IR_B2F にする。2026-12-25）。
// 大きさの違うものの混ざる読み書き・volatile・アトミック・添字のある読み書き・ほかへ渡すアドレスがあれば、その場所はそのまま
#define IR_M2R_MAX 32   // 値にする場所の大きさの上限

// 命令を pos の前に足す（ir_cur を一時的なブロックにして作り、つなぎ替える）
TLS static IrBlock ir_m2r_tmp;

static void ir_m2r_begin(void) {
  ir_m2r_tmp = (IrBlock){0};
  ir_cur = &ir_m2r_tmp;
}

static void ir_m2r_end(IrInst *pos) {
  for (IrInst *in = ir_m2r_tmp.first, *next; in; in = next) {
    next = in->next;
    in->bb = pos->bb;
    in->prev = pos->prev;
    in->next = pos;
    if (pos->prev)
      pos->prev->next = in;
    else
      pos->bb->first = in;
    pos->prev = in;
  }
}

static bool ir_m2r_size_ok(int64_t off, int size) {
  return (size == 1 || size == 2 || size == 4 || size == 8) && off % size == 0 && off / 8 == (off + size - 1) / 8;
}

// 場所の番号を、オフセットの小さい順に並べた表（ir_m2r_find が二分探索で引く。場所の範囲は重ならない）
TLS static int *ir_m2r_order;

// オフセット ofs を含む場所の番号（なければ -1）。前は番地ごとに全部の場所を順に比べていて、局所変数の多い
// 関数で重かった（Pi 5 で ir_mem2reg が 2%。2026-11-27）
static int ir_m2r_find(int64_t ofs) {
  int lo = 0, hi = ir_nslots;   // ir_m2r_order[lo..hi) のうち、オフセットが ofs 以下の最後
  while (lo < hi) {
    int mid = (lo + hi) / 2;
    if (ir_slots[ir_m2r_order[mid]].ofs <= ofs)
      lo = mid + 1;
    else
      hi = mid;
  }
  if (lo == 0)
    return -1;
  int i = ir_m2r_order[lo - 1];
  return ofs - ir_slots[i].ofs < MAX(ir_slots[i].var->ty->size, 1) ? i : -1;
}

static int ir_m2r_cmp(const void *x, const void *y) {
  int64_t a = ir_slots[*(const int *)x].ofs, b = ir_slots[*(const int *)y].ofs;
  return a < b ? -1 : a > b;
}

typedef struct {
  int *aslot;       // 命令（番号で引く）が指す場所の番号 + 1（0 はなし）
  int64_t *aoff;    // その場所の中の位置
  bool *esc, *acc;  // 場所ごと: アドレスが漏れる（値にできない）、読み書きがある
  uint8_t *fsz;     // 場所ごと: 浮動小数点の読み書きの大きさ（4・8。0 は整数だけ）
  uint8_t *isz;     // 場所ごと: 整数の読み書きの大きさ（1・2・4・8 の和）
  Obj ***fobj;      // 場所ごとの、塊（8 バイト。浮動小数点ならメンバー）の変数
  bool *filled;     // ブロックごと: 書き換えが済んだ
} IrM2r;

// 場所を指す命令を調べる
static void ir_m2r_find_addrs(IrM2r *M) {
  // アドレス: LADDR と、それに定数を足したもの
  for (int bi = 0; bi < ir_nrpo; bi++)
    for (IrInst *in = ir_rpo[bi]->first; in; in = in->next) {
      if (in->op == IR_LADDR) {
        int i = ir_m2r_find(in->imm);
        if (i >= 0) {
          M->aslot[in->id] = i + 1;
          M->aoff[in->id] = in->imm - ir_slots[i].ofs;
        }
      } else if (in->op == IR_ADD && in->a && M->aslot[in->a->id] && in->b && in->b->op == IR_CONST) {
        int s = M->aslot[in->a->id] - 1;
        int64_t o = M->aoff[in->a->id] + in->b->imm;
        if (o < 0 || o >= ir_slots[s].var->ty->size)
          M->esc[s] = true;
        M->aslot[in->id] = s + 1;
        M->aoff[in->id] = o;
      }
      // 命令が直接書く場所（構造体の戻り値・レジスタで渡された構造体の引数）
      if ((in->op == IR_CALL && in->ty && in->rtn_slot) || in->op == IR_PARAM_STRUCT) {
        int i = ir_m2r_find(in->rtn_slot);
        if (i >= 0)
          M->esc[i] = true;
      }
    }
}

// 場所 s の位置 off を、値 fp（浮動小数点か）の大きさ size で読み書きしてよいか
static bool ir_m2r_access_ok(IrM2r *M, int s, int64_t off, int size, bool fp) {
  if (!fp) {
    M->isz[s] |= size;
    return ir_m2r_size_ok(off, size);
  }
  if ((M->fsz[s] && M->fsz[s] != size) || size > 8)
    return false;
  M->fsz[s] = size;
  return off % size == 0;
}

// 場所を指す値の使い方を調べる
static void ir_m2r_find_uses(IrM2r *M) {
  for (int bi = 0; bi < ir_nrpo; bi++)
    for (IrInst *in = ir_rpo[bi]->first; in; in = in->next) {
      IrInst *ops[3] = {in->a, in->b, in->c};
      for (int k = 0; k < 3 + in->nargs; k++) {
        IrInst *o = k < 3 ? ops[k] : in->args[k - 3];
        if (!o || !M->aslot[o->id])
          continue;
        int s = M->aslot[o->id] - 1;
        bool ok = false;
        int64_t off = M->aoff[o->id] + in->imm;
        if (in->op == IR_LOAD && k == 0 && !in->c && !in->vol && !in->acq)
          ok = ir_m2r_access_ok(M, s, off, in->size, in->fp);
        else if (in->op == IR_STORE && k == 0 && in->b != o && !in->c && !in->vol)
          ok = ir_m2r_access_ok(M, s, off, in->size, in->b->fp);
        else if (in->op == IR_ADD && k == 0 && in->b && in->b->op == IR_CONST)
          ok = true;    // 足した先の使い方はその命令で調べる
        if (!ok)
          M->esc[s] = true;
        else if (in->op == IR_LOAD || in->op == IR_STORE)
          M->acc[s] = true;
      }
    }
}

// 場所 s の k 番目の塊の変数
static Obj *ir_m2r_obj(IrM2r *M, int s, int64_t k) {
  if (!M->fobj[s])
    M->fobj[s] = ir_alloc(sizeof(Obj *) * IR_M2R_MAX);
  if (!M->fobj[s][k]) {
    M->fobj[s][k] = ir_alloc(sizeof(Obj));
    M->fobj[s][k]->ty = !M->fsz[s] ? ty_ulong : M->fsz[s] == 4 ? ty_float : ty_double;
  }
  return M->fobj[s][k];
}

// 読み書き in を、塊（unit バイト）の変数 f の読み書きに（sh は塊の中の位置のビット数）。整数の塊はゼロ拡張して持つ
static void ir_m2r_access(IrBlock *bb, IrInst *in, Obj *f, int unit, int64_t sh) {
  if (ir_fp_ty(f->ty)) {
    if (in->op == IR_LOAD) {
      IrInst *v = ir_read_var(f, bb);
      if (!in->fp) {
        ir_m2r_begin();
        v = ir_un(IR_F2B, v);
        v->size = in->size;
        v = ir_ext(v, in->size, in->sign);
        ir_m2r_end(in);
      }
      in->repl = v;
      ir_repl_pending = true;
    } else {
      IrInst *v = ir_resolve(in->b);
      if (!v->fp) {
        ir_m2r_begin();
        v = ir_un(IR_B2F, v);
        ir_set_class(v, f->ty);
        ir_m2r_end(in);
      }
      ir_write_var(f, bb, v);
    }
    ir_remove(in);
    return;
  }
  ir_m2r_begin();
  if (in->op == IR_LOAD) {
    IrInst *v = ir_read_var(f, bb);
    ir_cur = &ir_m2r_tmp;   // ir_read_var は phi を bb に足すだけ（ir_cur は変えない）
    if (sh)
      v = ir_bin(IR_SHR, v, ir_const(sh));
    v = ir_ext(v, in->size, in->sign);
    ir_m2r_end(in);
    in->repl = v;
    ir_repl_pending = true;
    ir_remove(in);
    return;
  }
  IrInst *val = ir_resolve(in->b);
  if (in->size == unit) {
    val = ir_ext(val, unit, false);
  } else {
    IrInst *old = ir_read_var(f, bb);
    ir_cur = &ir_m2r_tmp;
    uint64_t m = (in->size == 4 ? 0xffffffffULL : in->size == 2 ? 0xffffULL : 0xffULL) << sh;
    IrInst *part = ir_ext(val, in->size, false);
    if (sh)
      part = ir_bin(IR_SHL, part, ir_const(sh));
    uint64_t rest = ~m & (unit == 8 ? ~0ULL : (1ULL << (8 * unit)) - 1);
    val = old->op == IR_UNDEF ? part : ir_bin(IR_OR, ir_bin(IR_AND, old, ir_const((int64_t)rest)), part);
  }
  ir_m2r_end(in);
  ir_write_var(f, bb, val);
  ir_remove(in);
}

// 前任がすべて済んだブロックなら封じる
static void ir_m2r_try_seal(IrM2r *M, IrBlock *bb) {
  if (bb->sealed)
    return;
  for (int q = 0; q < bb->npreds; q++)
    if (!M->filled[bb->preds[q]->id])
      return;
  ir_seal(bb);
}

static void ir_m2r_rewrite(IrM2r *M) {
  // 元の変数の「ブロックの最新の値」は SSA を作り終えたので要らない（空にして、塊の変数だけを引く。大きな関数で
  // ir_read_var が何百もの元の変数をたどっていた）
  for (int bi = 0; bi < ir_nrpo; bi++) {
    ir_rpo[bi]->sealed = false;
    ir_rpo[bi]->ndefs = 0;
  }
  IrBlock *saved_cur = ir_cur;
  for (int bi = 0; bi < ir_nrpo; bi++) {
    IrBlock *bb = ir_rpo[bi];
    ir_m2r_try_seal(M, bb);
    for (IrInst *in = bb->first, *next; in; in = next) {
      next = in->next;
      if ((in->op != IR_LOAD && in->op != IR_STORE) || !in->a || !M->aslot[in->a->id])
        continue;
      int s = M->aslot[in->a->id] - 1;
      if (M->esc[s] || !M->acc[s])
        continue;
      int64_t off = M->aoff[in->a->id] + in->imm;
      int unit = M->fsz[s] ? M->fsz[s] : M->isz[s] >= 8 ? 8 : M->isz[s] >= 4 ? 4 : M->isz[s] >= 2 ? 2 : 1;
      ir_m2r_access(bb, in, ir_m2r_obj(M, s, off / unit), unit, (off % unit) * 8);
    }
    M->filled[bb->id] = true;
    for (int q = 0; q < bb->nsucc; q++)
      ir_m2r_try_seal(M, bb->succ[q]);
  }
  for (int bi = 0; bi < ir_nrpo; bi++)
    ir_seal(ir_rpo[bi]);
  ir_cur = saved_cur;
  // 置き換えた読み出しを指し直す（新しい phi のうち自明なものは、作るときに取り除いてある）
  for (int bi = 0; bi < ir_nrpo; bi++)
    for (IrInst *in = ir_rpo[bi]->first, *next; in; in = next) {
      next = in->next;
      if (in->repl) {
        ir_remove(in);
        continue;
      }
      ir_resolve_operands(in);
    }
}

bool ir_mem2reg(void) {
  int ns = ir_nslots;
  if (!ns)
    return false;
  ir_m2r_order = ir_alloc(sizeof(int) * ns);
  for (int i = 0; i < ns; i++)
    ir_m2r_order[i] = i;
  qsort(ir_m2r_order, ns, sizeof(int), ir_m2r_cmp);

  IrM2r M = {.aslot = ir_alloc(sizeof(int) * (ir_nvals + 1)), .aoff = ir_alloc(sizeof(int64_t) * (ir_nvals + 1)),
             .esc = ir_alloc(ns), .acc = ir_alloc(ns), .fsz = ir_alloc(ns), .isz = ir_alloc(ns)};
  for (int i = 0; i < ns; i++) {
    Type *ty = ir_slots[i].var->ty;
    if (ir_slots[i].ofs >= 0 || ty->size <= 0 || ty->size > IR_M2R_MAX)
      M.esc[i] = true;    // スタックで渡された引数（入口で書かない）・大きいもの
  }
  ir_m2r_find_addrs(&M);
  ir_m2r_find_uses(&M);

  for (int i = 0; i < ns; i++)
    if (M.fsz[i] && (M.isz[i] & ~M.fsz[i]))
      M.esc[i] = true;
  bool any = false;
  for (int i = 0; i < ns; i++)
    if (M.acc[i] && !M.esc[i])
      any = true;
  if (!any)
    return false;

  M.fobj = ir_alloc(sizeof(Obj **) * ns);
  M.filled = ir_alloc(ir_nblocks);
  ir_m2r_rewrite(&M);
  return true;
}

// 局所変数がどれも値になって、スタックの上の場所を使わなくなったら、フレームを取らない（2026-12-25）。使う場所だけに
// 縮めることはしない（番地の計算をまとめた後の LADDR は、どの変数のものかわからないことがある）
void ir_drop_frame(void) {
  if (!ir_frame || ir_has_asm)
    return;
  for (int bi = 0; bi < ir_nrpo; bi++)
    for (IrInst *in = ir_rpo[bi]->first; in; in = in->next)
      if (in->op == IR_LADDR || in->fp_base || in->op == IR_PARAM_STRUCT || (in->op == IR_CALL && in->ty))
        return;
  ir_frame = 0;
}
