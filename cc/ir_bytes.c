// 中間表現: 1 バイトずつの読み書きを、まとめて 1 回に（2026-12-27。ユーザーと合意して DOOM・ssh の速さから）
//   b[0] << 24 | b[1] << 16 | b[2] << 8 | b[3]        → ldr・rev（並びが逆なら ldr だけ）
//   b[0] = v >> 24; b[1] = v >> 16; ...               → rev・str
//   x >> 24 | (x >> 8 & 0xff00) | ...                 → rev
//   b[0] = 'a'; b[1] = 'b'; ...                       → まとめた定数の str
// ファイルの形式・ネットワーク・圧縮・暗号のコードに多い。値を 8 つのバイトに分けて、それぞれがどこから来たかを調べる
// （GCC の bswap・store-merging の段と同じ考え）。番地を畳み込んだ後（ir_fold_addresses・ir_load_elim の後）に動かす。
// 境界のそろっていない読み書きになるので、MMU を有効にする前に動く os/ では使わない（-fno-tree-vectorize が印。Makefile の
// KSLIM_OSFLAGS と同じ理由）

#include "ir_int.h"

// 値の 1 バイト。B_ZERO は 0、B_VAL は値 v（LOAD なら読んだ値）の k 番目のバイト、B_SIGN は下のバイトの符号の広がり
enum { B_ZERO, B_VAL, B_SIGN };
typedef struct {
  IrInst *v;
  uint8_t kind, k;
} IrByte;

static void bytes_leaf(IrInst *v, IrByte *o) {
  for (int i = 0; i < 8; i++)
    o[i] = (IrByte){v, B_VAL, i};
}

static bool bytes_opaque(const IrByte *o) {   // 0 のバイトがなければ、ほかの値と合わせられない
  for (int i = 0; i < 8; i++)
    if (o[i].kind == B_ZERO)
      return false;
  return true;
}

// 下の n バイトだけにする。上は 0 か、符号の広がり
static void bytes_cut(IrByte *o, int n, bool sign) {
  uint8_t up = sign && n < 8 && o[n - 1].kind != B_ZERO ? B_SIGN : B_ZERO;
  for (int i = n; i < 8; i++)
    o[i] = (IrByte){.kind = up};
}

static void bytes_of(IrInst *v, IrByte *o, int *budget);

// 定数だけずらす・回す（8 の倍数）
static bool bytes_shift(IrInst *v, IrByte *o, int *budget) {
  if (v->b->op != IR_CONST || v->b->imm % 8 || v->b->imm <= 0 || v->b->imm >= (v->wform ? 32 : 64))
    return false;
  int s = (int)v->b->imm / 8, w = v->wform ? 4 : 8;
  IrByte x[8];
  bytes_of(v->a, x, budget);
  for (int i = 0; i < 8; i++) {
    int from = v->op == IR_SHL ? i - s : i + s;
    if (v->op == IR_ROR)
      from %= w;
    o[i] = i < w && from >= 0 && from < w ? x[from] : (IrByte){0};
  }
  return true;
}

// 重ならないバイトを合わせる（| と ^ と +。重ならなければ、どれも同じ）
static bool bytes_join(IrInst *v, IrByte *o, int *budget) {
  IrByte y[8];
  bytes_of(v->b, y, budget);
  if (bytes_opaque(y))
    return false;
  bytes_of(v->a, o, budget);
  for (int i = 0; i < 8; i++) {
    if (o[i].kind != B_ZERO && y[i].kind != B_ZERO)
      return false;
    if (o[i].kind == B_ZERO)
      o[i] = y[i];
  }
  if (v->wform)
    bytes_cut(o, 4, false);
  return true;
}

static bool bytes_and(IrInst *v, IrByte *o, int *budget) {
  if (v->b->op != IR_CONST)
    return false;
  uint64_t m = v->wform ? (uint32_t)v->b->imm : (uint64_t)v->b->imm;
  for (int i = 0; i < 8; i++)
    if ((m >> (8 * i) & 255) != 0 && (m >> (8 * i) & 255) != 255)
      return false;
  bytes_of(v->a, o, budget);
  for (int i = 0; i < 8; i++) {
    if (!(m >> (8 * i) & 255))
      o[i] = (IrByte){0};
    else if (o[i].kind == B_SIGN)
      return false;       // 符号の元のバイトと離れうる
  }
  return true;
}

// v の 8 バイトがどこから来たか。わからない計算は、v そのもののバイト
static void bytes_of(IrInst *v, IrByte *o, int *budget) {
  bool ok = false;
  if (--*budget > 0 && !v->fp)
    switch (v->op) {
    case IR_CONST:
      if ((ok = v->imm == 0))
        memset(o, 0, sizeof(IrByte) * 8);
      break;
    case IR_LOAD:
      if ((ok = !v->vol && !v->acq)) {
        bytes_leaf(v, o);
        bytes_cut(o, v->size, v->sign);
      }
      break;
    case IR_EXT:
      bytes_of(v->a, o, budget);
      bytes_cut(o, v->size, v->sign);
      ok = true;
      break;
    case IR_BSWAP: {
      IrByte x[8];
      bytes_of(v->a, x, budget);
      ok = true;
      for (int i = 0; i < 8; i++) {
        o[i] = i < v->size ? x[v->size - 1 - i] : (IrByte){0};
        ok &= o[i].kind != B_SIGN;
      }
      break;
    }
    case IR_SHL: case IR_SHR: case IR_ROR:
      ok = bytes_shift(v, o, budget);
      break;
    case IR_AND:
      ok = bytes_and(v, o, budget);
      break;
    case IR_OR: case IR_XOR: case IR_ADD:
      ok = !v->bshift && bytes_join(v, o, budget);
      break;
    default:
      break;
    }
  if (!ok)
    bytes_leaf(v, o);
}

// ---- 番地

typedef struct {
  IrInst *a, *c;
  bool fp;
  int shift;
  int64_t off;
} IrPlace;

// 足した定数を外に出す（64 ビットの足し算と、あふれない int の足し算だけ）
static IrInst *place_peel(IrInst *v, int64_t scale, int64_t *off) {
  while (v && (v->op == IR_ADD || v->op == IR_SUB) && !v->wform && !v->fp && v->b->op == IR_CONST) {
    *off += (v->op == IR_ADD ? v->b->imm : -v->b->imm) * scale;
    v = v->a;
  }
  return v;
}

static IrPlace place_of(IrInst *m) {
  IrPlace p = {.fp = m->fp_base, .shift = m->c ? m->shift : 0, .off = m->imm};
  p.a = place_peel(m->a, 1, &p.off);
  // [x, i] と t = x + i の [t, #1] を同じ形に
  if (!m->c && !m->fp_base && p.a->op == IR_ADD && !p.a->wform && !p.a->fp && !p.a->bshift) {
    p.c = place_peel(p.a->b, 1, &p.off);
    p.a = place_peel(p.a->a, 1, &p.off);
  } else {
    p.c = place_peel(m->c, (int64_t)1 << p.shift, &p.off);
  }
  if (p.c && p.c->op == IR_SHL && !p.c->wform && !p.shift && p.c->b->op == IR_CONST && p.c->b->imm > 0 && p.c->b->imm < 4) {
    p.shift = (int)p.c->b->imm;
    p.c = place_peel(p.c->a, (int64_t)1 << p.shift, &p.off);
  }
  return p;
}

static bool place_same(const IrPlace *x, const IrPlace *y) {
  return x->a == y->a && x->c == y->c && x->fp == y->fp && x->shift == y->shift;
}

// m（いちばん低い番地の読み書き）と同じ番地で、大きさ size の読み書きを作り、pos の前に置く
static IrInst *place_access(IrOp op, IrInst *m, int size, IrInst *pos) {
  IrInst *in = ir_new(op);
  in->a = m->a;
  in->c = m->c;
  in->imm = m->imm;
  in->fp_base = m->fp_base;
  in->shift = m->shift;
  in->size = size;
  if (m->c && m->shift && 1 << m->shift != size) {    // [a, c, lsl #k] は、k が大きさに合うときだけ
    IrInst *s = ir_new(IR_SHL), *t = ir_new(IR_ADD);
    s->a = m->c;
    s->b = ir_const_before(pos, m->shift);
    ir_insert_before(pos, s);
    t->a = m->a;
    t->b = s;
    ir_insert_before(pos, t);
    in->a = t;
    in->c = NULL;
    in->shift = 0;
  }
  ir_insert_before(pos, in);
  return in;
}

static bool touches_memory(IrInst *in) {     // LOAD・STORE のほかに、メモリを読み書きしうるもの
  switch (in->op) {
  case IR_CALL: case IR_MEMZERO: case IR_MEMCPY: case IR_VLD: case IR_VST: case IR_ASM: case IR_ASMOUT:
  case IR_PARAM_STRUCT: case IR_CAS: case IR_XCHG: case IR_FSQRT:
    return true;
  default:
    return false;
  }
}

static IrInst *insert_op(IrInst *pos, IrOp op, IrInst *a, IrInst *b, int size, bool sign) {
  IrInst *in = ir_new(op);
  in->a = a;
  in->b = b;
  in->size = size;
  in->sign = sign;
  ir_insert_before(pos, in);
  return in;
}

static IrInst *insert_bswap(IrInst *pos, IrInst *v, int n) {
  if (n == 2 && !ir_fits(v, 16, false))       // rev16 は、入力の上位が 0 のとき
    v = insert_op(pos, IR_EXT, v, NULL, 2, false);
  return insert_op(pos, IR_BSWAP, v, NULL, n, false);
}

// ---- 読むほう

// n バイトの読み出しの集まり b[0..n-1] を 1 回の読み出しに。before の前で使う
static IrInst *join_loads(IrInst *root, const IrByte *b, int n) {
  IrInst *ld[8];
  int nld = 0;
  for (int i = 0; i < n; i++)
    if (b[i].v->op != IR_LOAD || b[i].v->bb != root->bb || b[i].v->repl)
      return NULL;
  IrPlace p0 = place_of(b[0].v);
  int64_t o0 = p0.off + b[0].k;
  int dir = 0;
  for (int i = 0; i < n; i++) {
    IrPlace p = place_of(b[i].v);
    if (!place_same(&p, &p0))
      return NULL;
    if (i == 1)
      dir = p.off + b[i].k > o0 ? 1 : -1;
    if (p.off + b[i].k != o0 + (int64_t)dir * i)
      return NULL;
    int k = 0;
    while (k < nld && ld[k] != b[i].v)
      k++;
    if (k == nld)
      ld[nld++] = b[i].v;
  }
  const IrByte *low = dir > 0 ? &b[0] : &b[n - 1];
  if (nld < 2 || low->k)
    return NULL;
  if (n == 2 && (ld[0]->uses > 1 || ld[1]->uses > 1))   // 読み出しが残るなら、命令は減らない
    return NULL;
  // 最初の読み出しから最後の読み出しまでの間に、重なる書き込みがないこと
  IrInst *last = NULL;
  int left = nld, steps = 0;
  for (IrInst *in = root->prev; in && left; in = in->prev) {
    bool mine = false;
    for (int k = 0; k < nld; k++)
      mine |= ld[k] == in;
    if (mine) {
      last = last ? last : in;
      left--;
    } else if (last) {
      if (touches_memory(in) || (in->op == IR_LOAD && in->acq))
        return NULL;
      for (int k = 0; k < nld && in->op == IR_STORE; k++)
        if (ir_may_clobber(in, ld[k]))
          return NULL;
    }
    if (++steps > 400)
      return NULL;
  }
  if (left)
    return NULL;
  IrInst *r = place_access(IR_LOAD, low->v, n, last);
  r->tbaa = low->v->tbaa;
  for (int k = 0; k < nld; k++)
    if (ld[k]->tbaa != r->tbaa)
      r->tbaa = 0;
  return dir > 0 ? r : insert_bswap(root, r, n);
}

// in が、続いたバイトを集めた値なら、まとめた値を返す
static IrInst *join_bytes(IrInst *in) {
  IrByte b[8];
  int budget = 64;
  if (!bytes_join(in, b, &budget))
    return NULL;
  int n = b[7].kind == B_VAL ? 8 : b[3].kind == B_VAL ? 4 : 2;
  for (int i = 0; i < 8; i++)
    if (b[i].kind != (i < n ? B_VAL : b[7].kind))
      return NULL;
  bool sign = n < 8 && b[7].kind == B_SIGN;
  IrInst *r = NULL;
  bool one = true, rev = true;
  for (int i = 0; i < n; i++) {
    one &= b[i].v == b[0].v;
    rev &= b[i].k == n - 1 - i;
  }
  if (!one)
    r = join_loads(in, b, n);
  else if (rev)
    r = insert_bswap(in, b[0].v, n);
  if (!r || !sign)
    return r;
  if (r->op == IR_LOAD) {
    r->sign = true;
    return r;
  }
  return insert_op(in, IR_EXT, r, NULL, n, true);
}

// ---- 書くほう

#define RUN_MAX 32

typedef struct {
  IrInst *st;
  int64_t off;
  int seq;          // 出てくる順
} IrRunStore;

typedef struct {
  IrPlace place;
  IrRunStore s[RUN_MAX];
  int n;
} IrRun;

// s[0..m-1]（番地の順に続いた、合わせて n バイト）に書く値。1 回で書けなければ NULL。pos の前に作る
static IrInst *joined_value(const IrRunStore *s, int m, int n, IrInst *pos) {
  bool konst = true;
  uint64_t imm = 0;
  int at = 0;
  for (int i = 0; i < m; i++) {
    IrInst *v = s[i].st->b;
    int z = s[i].st->size;
    konst &= v->op == IR_CONST;
    if (konst)
      imm |= ((uint64_t)v->imm & (~0ull >> (64 - 8 * z))) << (8 * at);
    at += z;
  }
  if (konst) {
    if (n == 8 && m == 2 && imm)      // stp のほうがよい
      return NULL;
    return ir_const_before(pos, n == 4 ? (int64_t)(int32_t)imm : (int64_t)imm);
  }
  IrByte b[8];
  at = 0;
  for (int i = 0; i < m; i++) {
    IrByte x[8];
    int budget = 32;
    bytes_of(s[i].st->b, x, &budget);
    for (int k = 0; k < s[i].st->size; k++)
      b[at++] = x[k];
  }
  int dir = b[1].k > b[0].k ? 1 : -1;
  for (int i = 0; i < n; i++)
    if (b[i].kind != B_VAL || b[i].v != b[0].v || b[i].k != b[0].k + dir * i)
      return NULL;
  int lo = dir > 0 ? b[0].k : b[n - 1].k;
  IrInst *v = b[0].v;
  if (dir < 0 && n == 2 && (lo || !ir_fits(v, 16, false)))    // 命令が減らない
    return NULL;
  if (lo)
    v = insert_op(pos, IR_SHR, v, ir_const_before(pos, 8 * lo), 0, false);
  return dir > 0 ? v : insert_bswap(pos, v, n);
}

static bool join_stores(IrRunStore *s, int m, int n) {
  IrInst *last = s[0].st;
  int seq = s[0].seq;
  for (int i = 1; i < m; i++)
    if (s[i].seq > seq) {
      seq = s[i].seq;
      last = s[i].st;
    }
  IrInst *v = joined_value(s, m, n, last);
  if (!v)
    return false;
  IrInst *st = place_access(IR_STORE, s[0].st, n, last);
  st->b = v;
  st->tbaa = s[0].st->tbaa;
  for (int i = 0; i < m; i++) {
    if (s[i].st->tbaa != st->tbaa)
      st->tbaa = 0;
    ir_remove(s[i].st);
  }
  return true;
}

static bool run_flush(IrRun *r) {
  bool changed = false;
  for (int i = 1; i < r->n; i++)          // 番地の順に
    for (int k = i; k > 0 && r->s[k].off < r->s[k - 1].off; k--) {
      IrRunStore t = r->s[k];
      r->s[k] = r->s[k - 1];
      r->s[k - 1] = t;
    }
  for (int i = 0; i < r->n;) {
    int took = 0;
    for (int n = 8; n >= 2 && !took; n /= 2) {
      int m = 0, size = 0;
      while (i + m < r->n && size < n && r->s[i + m].off == r->s[i].off + size)
        size += r->s[i + m++].st->size;
      if (size == n && m >= 2 && join_stores(&r->s[i], m, n))
        took = m;
    }
    changed |= took > 0;
    i += took ? took : 1;
  }
  r->n = 0;
  return changed;
}

// in を、集めている書き込みの前後に動かせるか（重ならないか）
static bool run_clear_of(const IrRun *r, IrInst *in) {
  IrPlace p = place_of(in);
  bool same = !in->vol && place_same(&p, &r->place);
  for (int i = 0; i < r->n; i++)
    if (same ? p.off < r->s[i].off + r->s[i].st->size && r->s[i].off < p.off + in->size
             : in->op == IR_STORE ? ir_may_clobber(in, r->s[i].st) : ir_may_alias(in, r->s[i].st))
      return false;
  return true;
}

static bool join_block_stores(IrBlock *bb) {
  IrRun r = {.n = 0};
  bool changed = false;
  for (IrInst *in = bb->first, *next; in; in = next) {
    next = in->next;
    if (in->op == IR_LOAD || in->op == IR_STORE) {
      if (r.n && (in->acq || !run_clear_of(&r, in)))
        changed |= run_flush(&r);
      if (in->op == IR_LOAD || in->vol || in->b->fp || in->size > 4)
        continue;
      IrPlace p = place_of(in);
      if (r.n && !place_same(&p, &r.place)) {
        changed |= run_flush(&r);
      }
      if (r.n == RUN_MAX)
        changed |= run_flush(&r);
      r.place = p;
      r.s[r.n] = (IrRunStore){in, p.off, r.n};
      r.n++;
    } else if (r.n && touches_memory(in)) {
      changed |= run_flush(&r);
    }
  }
  return changed | run_flush(&r);
}

// 変えたら true（使われなくなった読み出し・計算は、呼び出し元の ir_dce が消す）
bool ir_join_bytes(void) {
  if (!opt_vectorize)
    return false;
  bool changed = false, counted = false;
  for (int i = 0; i < ir_nblocks; i++) {
    IrBlock *bb = ir_blocks[i];
    if (!bb->reachable)
      continue;
    int bytes = 0;                        // 1・2・4 バイトの読み書きの数（なければ見なくてよい）
    for (IrInst *in = bb->first; in; in = in->next)
      bytes += (in->op == IR_STORE && in->size <= 4) || in->op == IR_SHL || in->op == IR_ROR;
    if (bytes < 1)
      continue;
    // 外側の計算から（後ろから）
    for (IrInst *in = bb->last; in; in = in->prev) {
      if ((in->op != IR_OR && in->op != IR_XOR && in->op != IR_ADD) || in->bshift || in->fp || in->repl)
        continue;
      if (!counted)
        ir_count_uses();
      counted = true;
      IrInst *r = join_bytes(in);
      if (r) {
        in->repl = r;
        ir_repl_pending = changed = true;
      }
    }
  }
  if (ir_repl_pending)
    ir_fixup();
  if (changed)
    ir_dce();
  for (int i = 0; i < ir_nblocks; i++)
    if (ir_blocks[i]->reachable)
      changed |= join_block_stores(ir_blocks[i]);
  return changed;
}
