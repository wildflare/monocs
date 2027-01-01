// 中間表現: 命令の記録（IrRec。内蔵アセンブラがかけらとして読む）、tbz の届く範囲の書き直し

#include "ir_int.h"
#include <stdatomic.h>

//
// 出力
//
TLS int64_t ir_label_base;

// ir_emit_fn: 出力を記録にためる（emit_out が ir_rec_text を呼ぶ）
TLS IrRec *ir_recs;
TLS int ir_nrecs, ir_caprecs;
TLS bool ir_rec_on;                 // emit_out が記録に足す（gen_core.c）
TLS char *ir_rtext, *ir_rtext_end;
TLS char *ir_rpart;          // 改行で終わっていない行の続き
TLS int ir_rpart_len, ir_rpart_cap;

static void ir_rec_write_text(FILE *out);

char *ir_rec_store(const char *s, int len) {
  if (len + 1 > ir_rtext_end - ir_rtext) {
    size_t sz = len + 1 > 16384 ? (size_t)len + 1 : 16384;
    ir_rtext = ir_alloc_nz(sz);
    ir_rtext_end = ir_rtext + sz;
  }
  char *t = ir_rtext;
  memcpy(t, s, len);
  t[len] = '\0';
  ir_rtext += len + 1;
  return t;
}

// 記録の配列は関数をまたいで使い回す（0 にせず、広げるときだけ写す。2026-11-16。前は関数ごとに 4 から倍々に
// 広げ、そのたびに 0 にして写していた）。ゾーンのものなので、コンパイルの終わり（codegen_reset）に忘れる
void ir_rec_reserve(void) {
  if (ir_nrecs < ir_caprecs)
    return;
  ir_caprecs = ir_caprecs ? ir_caprecs * 2 : 1024;
  ir_recs = realloc(ir_recs, sizeof(IrRec) * ir_caprecs);
  ir_recs_keep = ir_recs;
  ir_capkeep = ir_caprecs;
}

// 今出している命令のソースの位置（ir_emit_inst が入れる。記録に付けて、並べ替えでも一緒に動く）
TLS int ir_rec_line, ir_rec_file;

// 書式済みの文字列を行に分けて記録する（emit_out から）
void ir_rec_text(const char *s, size_t n) {
  while (n) {
    const char *nl = memchr(s, '\n', n);
    size_t l = nl ? (size_t)(nl - s) : n;
    if (!nl || ir_rpart_len) {
      // 行の途中（続きは次の呼び出しで来る）か、前の途中の続き
      if (ir_rpart_len + (int)l > ir_rpart_cap) {
        int cap = (ir_rpart_len + (int)l) * 2 + 64;
        char *np = ir_alloc(cap);
        memcpy(np, ir_rpart, ir_rpart_len);
        ir_rpart = np;
        ir_rpart_cap = cap;
      }
      memcpy(ir_rpart + ir_rpart_len, s, l);
      ir_rpart_len += (int)l;
      if (!nl)
        return;
      ir_rec_push(ir_rpart, ir_rpart_len, IRR_LINE);
      ir_rpart_len = 0;
    } else {
      ir_rec_push(s, (int)l, IRR_LINE);
    }
    s = nl + 1;
    n -= l + 1;
  }
}

// 記録に移さず output_file（ir_emit_fn の間は作業用の文字列）に書かれたものを記録に移す
TLS char *ir_side_buf;

void ir_rec_take_side(void) {
  fflush(output_file);
  long n = ftell(output_file);
  if (n > 0) {
    ir_rec_text(ir_side_buf, (size_t)n);
    fseek(output_file, 0, SEEK_SET);
  }
}

// --- かけら（段階 2。2026-11-16）: 中間表現の関数の記録を、コンパイルの終わりまで残る場所（ゾーンの外）に
// 写し、アセンブリの文字列には「.slimcc_frag 番号」だけを書く。内蔵アセンブラが記録を読んで機械語にする
// （文字列を作って読み直さない）。同じプロセスで .o まで作るときだけ（opt_direct。libslimcc と、
// Linux 用のドライバの -c）。-S などでは今までどおり文字列を書く
TLS bool opt_direct;
// かけらの表。手分けして作る間（gen_jobs.c）は、頼んだコアの表に皆で足す（番号の順は動かすたびに変わるが、番号は組み立てるまでの
// 名前なので、出すコードには出ない）
struct SlimccFragTab {
  SlimccFrag *v;
  int n, cap;
  atomic_flag lock;
};
TLS static SlimccFragTab own_frags;
TLS static SlimccFragTab *shared_frags;

SlimccFragTab *slimcc_frag_tab(void) {
  return &own_frags;
}

void slimcc_frag_share(SlimccFragTab *t) {
  shared_frags = t;
}

static int frag_add(SlimccFrag f) {
  SlimccFragTab *t = shared_frags ? shared_frags : &own_frags;
  while (atomic_flag_test_and_set_explicit(&t->lock, memory_order_acquire))
    ;
  if (t->n == t->cap) {
    int cap = t->cap ? t->cap * 2 : 64;
    SlimccFrag *v = heap_try_malloc(sizeof(SlimccFrag) * cap);     // 失敗したときに、鍵を持ったまま抜けないように
    if (!v) {
      atomic_flag_clear_explicit(&t->lock, memory_order_release);
      heap_free(f.recs);
#ifdef SLIMCC_LIBRARY
      slimcc_out_of_memory();
#endif
      error("out of memory");
    }
    if (t->n)
      memcpy(v, t->v, sizeof(SlimccFrag) * t->n);
    heap_free(t->v);
    t->v = v;
    t->cap = cap;
  }
  int id = t->n++;
  t->v[id] = f;
  atomic_flag_clear_explicit(&t->lock, memory_order_release);
  return id;
}

TLS static const IrRec **frag_order;    // ir_rec_write が集める、並べ替えた後の順
TLS static int nfrag_order, capfrag_order;

static void frag_collect(const IrRec *r) {
  if (nfrag_order == capfrag_order) {
    // 関数をまたいで使い回す（ir_recs と同じ。コンパイルの終わりに ir_pool_forget で忘れる）
    capfrag_order = capfrag_order ? capfrag_order * 2 : 1024;
    frag_order = realloc(frag_order, sizeof(*frag_order) * capfrag_order);
    frag_order_keep = frag_order;
    capfrag_keep = capfrag_order;
  }
  frag_order[nfrag_order++] = r;
}

// かけらの記録の数の合計（内蔵アセンブラが記号の表の大きさを見込む）
int slimcc_frag_nrecs(void) {
  int n = 0;
  for (int i = 0; i < own_frags.n; i++)
    n += own_frags.v[i].n;
  return n;
}

const SlimccFrag *slimcc_frag_get(int id) {
  return id >= 0 && id < own_frags.n ? &own_frags.v[id] : NULL;
}

void slimcc_frag_free_all(void) {
  for (int i = 0; i < own_frags.n; i++)
    heap_free(own_frags.v[i].recs);
  heap_free(own_frags.v);
  own_frags.v = NULL;
  own_frags.n = own_frags.cap = 0;
}

// frag_order の記録を 1 つのかけらに写す（文字列も同じ塊に）
static int frag_make(void) {
  size_t strs = 0;
  for (int i = 0; i < nfrag_order; i++) {
    const IrRec *r = frag_order[i];
    if (r->kind == IRR_LINE)
      strs += r->len + 1;
    for (int k = 0; r->kind == IRR_INSN && k < r->nop; k++)
      if ((r->op[k].kind == AO_TEXT || r->op[k].kind == AO_SYM ||
           (r->op[k].kind == AO_MEM && (r->op[k].mode == AOM_GOTLO || r->op[k].mode == AOM_LO12))) && r->op[k].s)
        strs += strlen(r->op[k].s) + 1;
  }
  IrRec *recs = heap_malloc(sizeof(IrRec) * nfrag_order + strs + 1);
  char *pool = (char *)(recs + nfrag_order);
  for (int i = 0; i < nfrag_order; i++) {
    IrRec *r = &recs[i];
    *r = *frag_order[i];
    if (r->kind == IRR_LINE) {
      memcpy(pool, r->s, r->len);
      pool[r->len] = '\0';
      r->s = pool;
      pool += r->len + 1;
    }
    for (int k = 0; r->kind == IRR_INSN && k < r->nop; k++) {
      AOp *o = &r->op[k];
      if ((o->kind == AO_TEXT || o->kind == AO_SYM || (o->kind == AO_MEM && (o->mode == AOM_GOTLO || o->mode == AOM_LO12))) && o->s) {
        size_t l = strlen(o->s);
        memcpy(pool, o->s, l + 1);
        o->s = pool;
        pool += l + 1;
      }
    }
  }
  return frag_add((SlimccFrag){recs, nfrag_order});
}

// 分岐の行き先（b だけ。ほかは NULL）。名前の長さを *len に
static const char *frag_jmp_target(const IrRec *r, size_t *len) {
  if (r->kind == IRR_INSN) {
    if (r->nop != 1 || r->op[0].kind != AO_TEXT || strcmp(r->mn, "b"))
      return NULL;
    *len = strlen(r->op[0].s);
    return r->op[0].s;
  }
  if (r->kind == IRR_LINE && r->len > 3 && !memcmp(r->s, "\tb ", 3)) {
    *len = r->len - 3;
    return r->s + 3;
  }
  return NULL;
}

// codegen.c の peep_redunt_jmp と同じ: 「b L」のすぐ後に続くラベルの行に L があれば、その b を消す
// （文字列の道では関数の文字列全体にかかるので、かけらにも同じことをして結果をそろえる）
static void frag_peep_jmp(void) {
  int j = 0;
  for (int i = 0; i < nfrag_order; i++) {
    size_t nlen;
    const char *name = frag_jmp_target(frag_order[i], &nlen);
    bool drop = false;
    for (int k = i + 1; name && k < nfrag_order; k++) {
      const IrRec *l = frag_order[k];
      if (l->kind != IRR_LINE)
        break;
      size_t n = strcspn(l->s, ":;#\n");
      if ((int)n >= l->len || l->s[n] != ':')
        break;
      if (n == nlen && !memcmp(l->s, name, n)) {
        drop = true;
        break;
      }
    }
    if (!drop)
      frag_order[j++] = frag_order[i];
  }
  nfrag_order = j;
}

// tbz・tbnz の飛べる距離は ±32KB。関数の大きさの見積もり（記録 1 つを 1 命令、文字列の行は 1 行を 1 命令。
// ラベル・ディレクティブも数えるので多めに出る）が 28KB 以上なら、全部の tbz・tbnz を「逆の条件で次の命令を
// 飛び越し、b で飛ぶ」形にする（2026-11-27）
TLS int ir_ntbz;     // この関数で出した tbz・tbnz の数

void ir_relax_tbz(void) {
  int ntbz = ir_ntbz;
  ir_ntbz = 0;
  if (!ntbz || ir_nrecs * 4 < 28 * 1024)
    return;
  int n = ir_nrecs;
  for (int k = 0; k < 2 * ntbz; k++)
    ir_rec_reserve(), ir_nrecs++;
  int j = ir_nrecs;
  for (int i = n - 1; i >= 0; i--) {
    IrRec r = ir_recs[i];
    if (r.kind != IRR_INSN || (strcmp(r.mn, "tbz") && strcmp(r.mn, "tbnz"))) {
      ir_recs[--j] = r;
      continue;
    }
    char lb[64];
    int len = snprintf(lb, sizeof(lb), ".L.ir.tbz.%" PRIi64, count());
    char *name = ir_rec_store(lb, len);
    lb[len++] = ':';
    ir_recs[--j] = (IrRec){ir_rec_store(lb, len), len, IRR_LINE};
    IrRec b = r;
    b.mn = "b";
    b.nop = 1;
    b.op[0] = r.op[2];
    b.op[1] = b.op[2] = b.op[3] = (AOp){0};
    ir_recs[--j] = b;
    r.mn = !strcmp(r.mn, "tbz") ? "tbnz" : "tbz";
    r.op[2] = (AOp){.kind = AO_TEXT, .s = name};
    ir_recs[--j] = r;
  }
  if (j != 0)
    internal_error();
}

// となりどうしの書き込みを stp に（2026-12-23）: str a, [b, #o]・str c, [b, #o + 大きさ]。A53 では stp は str 1 つと同じ
// 1 サイクル（実機で測った）。ldp は ldr 2 つと同じ 2 サイクルなので、読み出しはまとめない。先の書き込みを後の所へ下げる
// ので、間にあってよいのは、b も先の値も書き換えない計算と、同じ土台の重ならない読み書きだけ
#define PAIR_WINDOW 6

static int pair_size(const IrRec *r) {
  if (r->kind != IRR_INSN || r->vol || r->nop != 2 || r->mn[0] != 's' || r->mn[1] != 't' || r->mn[2] != 'r' || r->mn[3] ||
      r->op[0].kind != AO_REG || r->op[1].kind != AO_MEM || (r->op[1].mode != AOM_OFF && r->op[1].mode != AOM_OFF0))
    return 0;
  switch (r->op[0].c) {
  case 'w': case 's': return 4;
  case 'x': case 'd': return 8;
  case 'q': return 16;
  default: return 0;
  }
}

// 間にあってよいのは、結果を 1 つのレジスタに書くとわかっている命令だけ
static bool pair_plain(const IrRec *r) {
  static const char *const names[] = {"add", "adrp", "and", "asr", "cset", "eor", "fadd", "fcvt", "fcvtzs", "fdiv", "fmadd",
                                      "fmov", "fmsub", "fmul", "fnmsub", "fsub", "lsl", "lsr", "madd", "mov", "movk", "movz",
                                      "mul", "orr", "scvtf", "sub", "sxtw", "cmp", "uxtw"};
  for (int i = 0; i < (int)(sizeof(names) / sizeof(*names)); i++)
    if (names[i][0] == r->mn[0] && !strcmp(names[i], r->mn))
      return r->nop && r->op[0].kind == AO_REG;
  return false;
}

static bool pair_same_reg(const AOp *a, const AOp *b) {
  bool ga = a->c == 'x' || a->c == 'w', gb = b->c == 'x' || b->c == 'w';
  return ga == gb && a->r == b->r;
}

static bool ir_pair_store(IrRec *r, int left) {
  int size = pair_size(r);
  AOp base = aX(r->op[1].r);
  for (int k = 1; k <= PAIR_WINDOW && k < left; k++) {
    IrRec *t = r + k;
    if (t->kind != IRR_INSN || t->vol)
      return false;
    int ts = pair_size(t);
    int64_t d = ts ? t->op[1].imm - r->op[1].imm : 0;
    if (ts && t->op[1].r == r->op[1].r) {
      if (ts == size && t->op[0].c == r->op[0].c && (d == size || d == -size)) {
        IrRec *lo = d > 0 ? r : t;
        int64_t o = lo->op[1].imm;
        if (o % size || o < -64 * size || o > 63 * size)
          return false;
        AOp x = lo->op[0], y = (d > 0 ? t : r)->op[0], m = lo->op[1];
        t->mn = "stp";
        t->nop = 3;
        t->op[0] = x;
        t->op[1] = y;
        t->op[2] = m;
        return true;
      }
      if (d < size && d > -ts)
        return false;
      continue;
    }
    if (ts)
      return false;
    bool load = !strcmp(t->mn, "ldr") && t->nop == 2 && t->op[1].kind == AO_MEM && t->op[1].mode == AOM_OFF &&
                t->op[1].r == r->op[1].r && (t->op[1].imm >= r->op[1].imm + size || t->op[1].imm + 16 <= r->op[1].imm);
    if ((!load && !pair_plain(t)) || pair_same_reg(&t->op[0], &base) || pair_same_reg(&t->op[0], &r->op[0]))
      return false;
  }
  return false;
}

void ir_pair_stores(void) {
  int j = 0;
  for (int i = 0; i < ir_nrecs; i++) {
    if (pair_size(&ir_recs[i]) && ir_pair_store(&ir_recs[i], ir_nrecs - i))
      continue;
    if (j != i)
      ir_recs[j] = ir_recs[i];
    j++;
  }
  ir_nrecs = j;
}

// 並べ替える範囲（ir_recs[i] の IRR_HOT_BEGIN から IRR_HOT_END まで）を並べ替えて書き、終わりの番号を返す。
// 並べ替えは行の文字列を読むので、型付きの記録は文字列にして渡す
static int ir_rec_write_hot(int i, FILE *out) {
  char line[1024];
  int j = i + 1;
  while (j < ir_nrecs && ir_recs[j].kind != IRR_HOT_END)
    j++;
  for (int k = i + 1; k < j; k++)
    if (ir_recs[k].kind == IRR_INSN) {
      int n = ir_rec_print(line, &ir_recs[k]);
      ir_recs[k].s = ir_rec_store(line, n);
      ir_recs[k].len = n;
    }
  sch_lines(ir_recs + i + 1, j - i - 1, out);
  return j;
}

void ir_rec_write(FILE *out) {
  if (!opt_direct) {
    ir_rec_write_text(out);
    return;
  }
  if (ir_rpart_len)
    internal_error();
  // 並べ替えた後の順に記録を集めて、かけらにする
  frag_order = frag_order_keep;
  capfrag_order = capfrag_keep;
  nfrag_order = 0;
  for (int i = 0; i < ir_nrecs; i++) {
    IrRec *r = &ir_recs[i];
    if (r->kind == IRR_HOT_BEGIN) {
      sch_rec = frag_collect;
      i = ir_rec_write_hot(i, out);
      sch_rec = NULL;
      continue;
    }
    if (r->kind == IRR_INSN || r->kind == IRR_LINE)
      frag_collect(r);
  }
  frag_peep_jmp();
  {
    char line[32];
    memcpy(line, "\t.slimcc_frag ", 14);
    int n = 14 + ao_putd(line + 14, frag_make());
    line[n++] = '\n';
    fwrite(line, 1, n, out);
  }
}

// 記録を書く（ループの中の範囲は並べ替える。並べ替えは行の文字列を読むので、型付きの記録は文字列にして渡す）
static void ir_rec_write_text(FILE *out) {
  if (ir_rpart_len)
    internal_error();
  char line[1024];
  for (int i = 0; i < ir_nrecs; i++) {
    IrRec *r = &ir_recs[i];
    if (r->kind == IRR_HOT_BEGIN) {
      i = ir_rec_write_hot(i, out);
      continue;
    }
    if (r->kind == IRR_INSN) {
      int n = ir_rec_print(line, r);
      line[n++] = '\n';
      fwrite(line, 1, n, out);
      continue;
    }
    if (r->kind != IRR_LINE)
      continue;
    fwrite(r->s, 1, r->len, out);
    fputc('\n', out);
  }
}
