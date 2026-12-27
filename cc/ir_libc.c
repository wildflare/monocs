// 中間表現: 大きさが定数の memcpy・memmove・memset・memcmp と、abs、文字列リテラルの strlen を、呼び出しにせず命令に
//
// memcpy(&v, p, 8) のような「番地のそろっていない読み書き」の書き方が、GCC と同じくロード 1 つになる（2026-12-25）。
// 部品（8・4・2・1 バイト）ごとの読み書きにするので、ir_mem2reg が局所変数を値にできる。型の組は 0（何とでも重なる）。
// そろっていない番地の読み書きになりうるが、libc の memcpy（NEON 版）も小さな大きさでは同じことをする。
// この翻訳単位で定義している（memcpy 自身の中など）ときは、そのまま呼ぶ。

#include "ir_int.h"

#define IR_LIBC_PIECES 32     // 部品ごとの読み書きにする大きさの上限
#define IR_LIBC_COPY 64       // IR_MEMCPY・IR_MEMZERO にする大きさの上限（これより大きければ呼ぶ）
#define IR_LIBC_CMP 16        // memcmp の上限

typedef struct { int ofs, size; } IrPiece;

// n バイトを部品に分ける。半端は、前の部品と重なる 1 つにまとめる（7 = 4 + 重なる 4）
static int ir_split(int n, IrPiece *p) {
  int k = 0, i = 0;
  for (; n - i >= 8; i += 8)
    p[k++] = (IrPiece){i, 8};
  int rem = n - i, big = rem >= 4 ? 4 : rem >= 2 ? 2 : 1;
  if (!rem)
    return k;
  if (rem == big || (rem - big == 1 && !k) || (rem == 6 && !k)) {     // 1 つか、そろった 2 つで済む
    p[k++] = (IrPiece){i, big};
    if (rem > big)
      p[k++] = (IrPiece){i + big, rem - big};
    return k;
  }
  if (i)
    p[k++] = (IrPiece){n - 8, 8};
  else
    p[k++] = (IrPiece){0, 4}, p[k++] = (IrPiece){n - 4, 4};
  return k;
}

static Type *ir_uint_ty(int size) {
  return size == 8 ? ty_ulong : size == 4 ? ty_uint : size == 2 ? ty_ushort : ty_uchar;
}

static Node *ir_strip_ptr_cast(Node *node) {
  while (node->kind == ND_CAST && node->ty->kind == TY_PTR &&
         (node->m.lhs->ty->kind == TY_PTR || node->m.lhs->ty->kind == TY_ARRAY))
    node = node->m.lhs;
  return node;
}

// 文字列リテラル（要素が 1 バイト）なら、その変数
static Obj *ir_literal_arg(Node *node) {
  node = ir_strip_ptr_cast(node);
  if (node->kind != ND_VAR || !node->m.var->is_string_lit || !node->m.var->init_data ||
      node->ty->kind != TY_ARRAY || node->ty->base->size != 1)
    return NULL;
  return node->m.var;
}

// 部品を読む。文字列リテラルの 4 バイトまでは定数に
static IrInst *ir_load_part(IrInst *addr, Obj *lit, IrPiece p) {
  if (lit && p.size <= 4 && p.ofs + p.size <= lit->ty->size) {
    uint32_t v = 0;
    for (int i = 0; i < p.size; i++)
      v |= (uint32_t)(uint8_t)lit->init_data[p.ofs + i] << (8 * i);
    return ir_const(v);
  }
  return ir_load_piece(addr, p.ofs, ir_uint_ty(p.size));
}

// 名前が name で、この翻訳単位で定義していない関数の呼び出しなら、引数を a に（数が n でなければ false）
static bool ir_libc_call(Node *node, const char *name, Node **a, int n) {
  if (node->kind != ND_FUNCALL || !is_direct_fncall(node->call.expr))
    return false;
  Obj *fn = node->call.expr->m.var;
  if (!fn->name || fn->name[0] != name[0] || strcmp(fn->name, name) || fn->is_definition || fn->is_static)
    return false;
  int k = 0;
  for (Obj *p = node->call.args; p; p = p->param_next, k++) {
    if (k == n || !ir_scalar_ty(p->ty) || !ir_scalar_ty(p->arg_expr->ty))
      return false;
    a[k] = p->arg_expr;
  }
  return k == n;
}

static IrInst *ir_copy_const(Node *dst, Node *src, int64_t n, bool overlap) {
  IrInst *d = ir_expr(dst), *s = ir_expr(src);
  if (n > IR_LIBC_PIECES) {
    ir_memcpy(d, s, n);
    return d;
  }
  IrPiece p[IR_LIBC_PIECES / 8 + 2];
  IrInst *v[IR_LIBC_PIECES / 8 + 2];
  Obj *lit = overlap ? NULL : ir_literal_arg(src);
  int k = ir_split(n, p);
  for (int i = 0; i < k; i++)         // 重なっていてもよいように、全部読んでから書く
    v[i] = ir_load_part(s, lit, p[i]);
  for (int i = 0; i < k; i++)
    ir_store_piece(d, p[i].ofs, v[i], ir_uint_ty(p[i].size));
  return d;
}

static IrInst *ir_fill_const(Node *dst, int64_t c, int64_t n) {
  IrInst *d = ir_expr(dst);
  if (n > IR_LIBC_PIECES) {
    IrInst *in = ir_new(IR_MEMZERO);
    in->a = d;
    in->imm = n;
    ir_emit(in);
    return d;
  }
  IrPiece p[IR_LIBC_PIECES / 8 + 2];
  int k = ir_split(n, p);
  for (int i = 0; i < k; i++) {
    uint64_t v = (c & 0xff) * 0x0101010101010101ULL;
    ir_store_piece(d, p[i].ofs, ir_const((int64_t)(p[i].size == 8 ? v : v & ((1ULL << (8 * p[i].size)) - 1))),
                   ir_uint_ty(p[i].size));
  }
  return d;
}

// 呼び出し node を命令にする。できなければ NULL（普通に呼ぶ）
IrInst *ir_libc_inline(Node *node) {
  Node *a[3];
  int64_t n, c;
  if (ir_libc_call(node, "strlen", a, 1)) {
    Obj *lit = ir_literal_arg(a[0]);
    return lit && memchr(lit->init_data, 0, lit->ty->size) ? ir_const(strlen(lit->init_data)) : NULL;
  }
  // abs・labs・llabs は cneg に（2026-12-27。DOOM の FixedDiv は、2 回の呼び出しが時間の半分以上だった）
  if ((ir_libc_call(node, "abs", a, 1) || ir_libc_call(node, "labs", a, 1) || ir_libc_call(node, "llabs", a, 1)) &&
      is_integer(node->ty) && node->call.args->ty->size == node->ty->size && node->ty->size >= 4) {
    IrInst *v = ir_cast(ir_expr(a[0]), a[0]->ty, node->ty);
    IrInst *neg = ir_un(IR_NEG, v);
    neg->nsw = node->ty->size == 4;
    neg = ir_normalize(neg, node->ty);
    IrInst *ge = ir_bin(IR_CMP, v, ir_const(0));
    ge->cond = CC_GE;
    IrInst *in = ir_new(IR_SELECT);
    in->a = ge;
    in->b = v;
    in->c = neg;
    return ir_emit(in);
  }
  bool copy = ir_libc_call(node, "memcpy", a, 3), move = !copy && ir_libc_call(node, "memmove", a, 3);
  if (copy || move) {
    if (!is_const_expr(a[2], &n) || n < 0 || n > (copy ? IR_LIBC_COPY : IR_LIBC_PIECES))
      return NULL;
    return ir_copy_const(a[0], a[1], n, move);
  }
  if (ir_libc_call(node, "memset", a, 3)) {
    if (!is_const_expr(a[2], &n) || !is_const_expr(a[1], &c) || n < 0 ||
        n > ((c & 0xff) ? IR_LIBC_PIECES : IR_LIBC_COPY))
      return NULL;
    return ir_fill_const(a[0], c, n);
  }
  return NULL;
}

// 同じか違うかだけを見る memcmp（!memcmp(…)、memcmp(…) == 0、if (memcmp(…)) など）: 違えば 0 でない値。できなければ NULL
IrInst *ir_memcmp_differs(Node *node) {
  Node *a[3];
  int64_t n;
  while (node->kind == ND_CAST && is_integer(node->ty) && (node->ty->size >= 4 || node->ty->kind == TY_BOOL) &&
         is_integer(node->m.lhs->ty))
    node = node->m.lhs;
  if (!ir_libc_call(node, "memcmp", a, 3) || !is_const_expr(a[2], &n) || n < 1 || n > IR_LIBC_CMP)
    return NULL;
  IrInst *x = ir_expr(a[0]), *y = ir_expr(a[1]);
  Obj *lx = ir_literal_arg(a[0]), *ly = ir_literal_arg(a[1]);
  IrPiece p[IR_LIBC_CMP / 8 + 2];
  int k = ir_split(n, p);
  IrInst *r = NULL;
  for (int i = 0; i < k; i++) {
    IrInst *u = ir_load_part(x, lx, p[i]), *v = ir_load_part(y, ly, p[i]);
    if (k == 1) {
      r = ir_bin(IR_CMP, u, v);
      r->cond = CC_NE;
      return r;
    }
    u = ir_bin(IR_XOR, u, v);
    r = r ? ir_bin(IR_OR, r, u) : u;
  }
  return r;
}
