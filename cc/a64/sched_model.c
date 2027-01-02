// 命令の並べ替え（-fschedule-insns2。既定で使う。-fno-schedule-insns2 でしない。2026-11-15）
//
// 中間表現から出した関数のうち、ループの中のブロックのアセンブリ（レジスタを割り当てた後の文字列。
// ir_emit_fn が渡す。ir_hot_blocks）を、基本ブロックの中で Cortex-A53（Zero 2 W）に合わせて並べ替える。A53 は命令を順にしか実行せず
// （1 サイクルに 2 つまで）、結果がまだできていない値を使う命令が来ると、そこで後ろも全部止まる。
// そこで、結果が遅い命令（ロード・掛け算・浮動小数点）を前へ、その結果を使う命令を後ろへ動かし、
// 間にほかの仕事を入れる。
//
// 遅延と同時に出せる組は、実機で測った値（tools/perf/a53lat.c。ARM は A53 の表を公開していない）:
// - 出す数: 1 サイクルに 2 つ。ロード・ストアは 1 つ（ldp・q レジスタの読み出しは 2 サイクル）、掛け算は
//   w が毎サイクル・x が 2 サイクルに 1 つ、割り算は終わるまで次を受けない。浮動小数点の足し算・
//   掛け算は 2 つ、積和は 1 つ（両方を使う）、割り算・平方根は終わるまで次を受けない。
// - 結果: ふつうの演算 1、ロード 2（浮動小数点のレジスタへは 3、ldp は 3）、掛け算 w 2・x 3、
//   umulh・smulh 5、割り算 w 11・x 19（値が大きいとき。小さいと 3）、浮動小数点 4（fmov 1）、積和 8、
//   scvtf 5、fcvtzs 2、fdiv・fsqrt d 22・s 13。
// - 受け取る側: ロード・ストアの番地、ずらす・取り出す命令（lsl・ubfx・sxtw などの即値の形）の入力、
//   add などのずらす・広げる側の入力、掛け算・割り算の入力は 1 サイクル早く要る（+1）。ストアの値・
//   浮動小数点から整数への fmov は 1 遅くてよい（-1）。積和の足す側は 4 遅くてよい。
//
// 区切り（動かさない。その前の命令はすべて前に、後の命令はすべて後に残る）: ラベル、ディレクティブ、
// 分岐・呼び出し・ret、表にない命令（dmb・ldar・mrs・ベクトルの命令など）、sp・x29・x30 を書く命令
// （割り込みが同じスタックを使うので、sp より下への読み書きを sp を動かす命令の向こうへ出さない）、
// インラインアセンブリと volatile・アトミックの読み書き（ir_emit_inst が SCH_FIXED_BEGIN・END の行で囲む）。
// メモリ: ロードどうしは入れ替える。ストアとは、同じ土台のレジスタ（間で書き換えていない）・即値の
// オフセットで範囲が重ならないとわかるときだけ入れ替える。
// 並べ替えた順が（同じ模型で数えて）元の順より速くならなければ、元の順のまま出す。2 命令までの並びは
// 読み解かない（並べ替えても速くならない）。出力は入力の行の並べ替えだけで、行の中身は変えない。
//
// 効果（実機、2026-11-15）: nbody（浮動小数点）5.66 → 4.98 秒。整数・分岐の多いもの（primes・strhash・
// primes_mc）は変わらない（ブロックが小さく、動かせる命令がほとんどない）。コンパイルの時間は 2〜3% 増える
// （ループの外にもかけると 10〜12%）。

#include "sched_int.h"

// SCH_FIXED_BEGIN・SCH_FIXED_END・SCH_FREE_LABEL は ir_*.c にある（ir_emit_inst・ir_emit_fn が出す）
#define SCH_MAX 64          // 1 回に並べ替える命令の数（長いブロックはここで切る）

// i の結果を j が待つサイクル数（依存がなければ -1）
static int sch_dep(const SchIns *a, const SchIns *b) {
  int l = -1;
  if (sch_meets(&a->defs, &b->uses)) {
    for (int k = 0; k < 2; k++) {
      uint64_t m = a->defs.w[k] & b->uses.w[k];
      while (m) {
        int bit = sch_ctz(m);
        m &= m - 1;
        int r = k * 64 + bit;
        int lr = a->lat;
        if (sch_has(&b->early, r))
          lr++;
        if (sch_has(&b->late, r))
          lr--;
        if (sch_has(&b->acc, r))
          lr -= 4;
        if (lr < 1)
          lr = 1;
        if (lr > l)
          l = lr;
      }
    }
  }
  if (l < 1 && sch_meets(&a->defs, &b->defs))
    l = 1;
  if (l < 0 && sch_meets(&a->uses, &b->defs))
    l = 0;
  if (a->mem && b->mem && (a->mem == 2 || b->mem == 2)) {
    bool alias = true;
    if (a->known && b->known && a->base == b->base && a->basever == b->basever &&
        (a->off + a->size <= b->off || b->off + b->size <= a->off))
      alias = false;
    if (alias) {
      int lm = a->mem == 2 && b->mem == 1 ? 1 : 0;
      if (lm > l)
        l = lm;
    }
  }
  return l;
}

typedef struct {
  int cyc;
  int slots;
  int fp;
  int ls_free, mul_free, div_free, fdiv_free;
} SchState;

static bool sch_fits(SchState *st, const SchIns *in) {
  if (st->slots >= 2)
    return false;
  switch (in->pipe) {
  case SP_LS:
    return st->ls_free <= st->cyc;
  case SP_MUL:
    return st->mul_free <= st->cyc;
  case SP_DIV:
    return st->div_free <= st->cyc;
  case SP_FP:
    return st->fp < 2;
  case SP_FMA:
    return st->fp == 0;
  case SP_FDIV:
    return st->fp < 2 && st->fdiv_free <= st->cyc;
  }
  return true;
}

static void sch_take(SchState *st, const SchIns *in) {
  st->slots++;
  switch (in->pipe) {
  case SP_LS: st->ls_free = st->cyc + in->occ; break;
  case SP_MUL: st->mul_free = st->cyc + in->occ; break;
  case SP_DIV: st->div_free = st->cyc + in->occ; break;
  case SP_FP: st->fp++; break;
  case SP_FMA: st->fp = 2; break;
  case SP_FDIV: st->fp++; st->fdiv_free = st->cyc + in->occ; break;
  }
}

static void sch_next_cycle(SchState *st) {
  st->cyc++;
  st->slots = 0;
  st->fp = 0;
}

TLS static int8_t sch_lat[SCH_MAX + 1][SCH_MAX + 1];

// 命令 i を cyc に出したとき、終わり（区切りの命令が出せる・結果ができる）
static int sch_done(const SchIns *ins, int i, int cyc, const SchIns *term) {
  if (term) {
    int l = sch_lat[i][SCH_MAX];
    return l >= 0 ? cyc + l : cyc + 1;
  }
  return cyc + (ins[i].lat > 0 ? ins[i].lat : 1);
}

// 元の順に出したときの、終わりまでのサイクル数
static int sch_simulate(SchIns *ins, int n, SchIns *term) {
  SchState st = {0};
  int ready[SCH_MAX];
  for (int i = 0; i < n; i++)
    ready[i] = 0;
  int end = 0;
  for (int i = 0; i < n; i++) {
    while (st.cyc < ready[i])
      sch_next_cycle(&st);
    while (!sch_fits(&st, &ins[i]))
      sch_next_cycle(&st);
    sch_take(&st, &ins[i]);
    for (int j = i + 1; j < n; j++)
      if (sch_lat[i][j] >= 0 && st.cyc + sch_lat[i][j] > ready[j])
        ready[j] = st.cyc + sch_lat[i][j];
    int d = sch_done(ins, i, st.cyc, term);
    if (d > end)
      end = d;
  }
  return end;
}

// ins[0..n-1]（区切りなし）を並べ替えて out に書く。term はその後の区切りの命令（なければ NULL）
// 並べ替えた行を書く。sch_rec が非 NULL なら（かけらを作るとき）記録を集める
TLS void (*sch_rec)(const IrRec *r);

static void sch_put_rec(const IrRec *r, const char *text, int len, FILE *out) {
  if (sch_rec) {
    sch_rec(r);
    return;
  }
  fwrite(text, 1, len, out);
  fputc('\n', out);
}

static void sch_region(SchIns *ins, int n, SchIns *term, FILE *out) {
  if (n <= 1) {
    for (int i = 0; i < n; i++)
      sch_put_rec(ins[i].rec, ins[i].text, ins[i].len, out);
    return;
  }
  // 土台のレジスタを最後に書いた命令（オフセットで比べてよいか）
  int16_t lastdef[65];
  for (int r = 0; r < 65; r++)
    lastdef[r] = -1;
  for (int i = 0; i < n; i++) {
    if (ins[i].base >= 0)
      ins[i].basever = lastdef[(int)ins[i].base];
    for (int k = 0; k < 2; k++)
      for (uint64_t m = ins[i].defs.w[k]; m; m &= m - 1)
        lastdef[k * 64 + sch_ctz(m)] = (int16_t)i;
  }
  uint64_t preds[SCH_MAX] = {0};
  for (int j = 0; j < n; j++) {
    for (int i = 0; i < j; i++) {
      int l = sch_dep(&ins[i], &ins[j]);
      sch_lat[i][j] = (int8_t)l;
      if (l >= 0)
        preds[j] |= 1ULL << i;
    }
    for (int i = j; i < n; i++)
      sch_lat[i][j] = -1;
    sch_lat[j][SCH_MAX] = term ? (int8_t)sch_dep(&ins[j], term) : -1;
  }

  // 終わりまでの長さ（遅延の和の最大）
  int height[SCH_MAX];
  for (int i = n - 1; i >= 0; i--) {
    int h = ins[i].lat;
    if (term && sch_lat[i][SCH_MAX] > h)
      h = sch_lat[i][SCH_MAX];
    for (int j = i + 1; j < n; j++)
      if (sch_lat[i][j] >= 0 && sch_lat[i][j] + height[j] > h)
        h = sch_lat[i][j] + height[j];
    height[i] = h;
  }

  // 元の順がもう、いちばん長い道（と、出す数の下限）どおりなら、そのまま
  int t_orig = sch_simulate(ins, n, term);
  int bound = (n + 1) / 2;
  for (int i = 0; i < n; i++)
    if (height[i] > bound)
      bound = height[i];
  if (t_orig <= bound) {
    for (int i = 0; i < n; i++)
      sch_put_rec(ins[i].rec, ins[i].text, ins[i].len, out);
    return;
  }

  // 一番長い道の上にあるものから、出せるときに出す
  int order[SCH_MAX], ready[SCH_MAX];
  for (int i = 0; i < n; i++)
    ready[i] = 0;
  uint64_t done = 0;
  SchState st = {0};
  int t_new = 0;
  for (int k = 0; k < n; k++) {
    for (;;) {
      int best = -1;
      for (int i = 0; i < n; i++) {
        if ((done >> i) & 1 || (preds[i] & ~done) || ready[i] > st.cyc || !sch_fits(&st, &ins[i]))
          continue;
        if (best < 0 || height[i] > height[best])
          best = i;
      }
      if (best >= 0) {
        order[k] = best;
        done |= 1ULL << best;
        sch_take(&st, &ins[best]);
        for (int j = best + 1; j < n; j++)
          if (sch_lat[best][j] >= 0 && st.cyc + sch_lat[best][j] > ready[j])
            ready[j] = st.cyc + sch_lat[best][j];
        int d = sch_done(ins, best, st.cyc, term);
        if (d > t_new)
          t_new = d;
        break;
      }
      sch_next_cycle(&st);
    }
  }

  // 並べ替えて速くならなければ、元の順のまま
  for (int k = 0; k < n; k++) {
    int i = t_new < t_orig ? order[k] : k;
    sch_put_rec(ins[i].rec, ins[i].text, ins[i].len, out);
  }
}

// 軽く見て、区切り（空・ラベル・ディレクティブ・印・分岐・呼び出し・ret）か。q は前後の空白を除いた行
static bool sch_cheap_boundary(const char *q, int ql) {
  if (ql == 0)
    return true;
  char c = q[0];
  if (c == '.' || (unsigned char)c < ' ' || q[ql - 1] == ':')
    return true;
  int mn = 0;
  while (mn < ql && q[mn] != ' ' && q[mn] != '\t')
    mn++;
  if (c == 'b')   // b、b.cond、bl、blr、br
    return mn == 1 || q[1] == '.' || (mn == 2 && (q[1] == 'l' || q[1] == 'r')) ||
           (mn == 3 && q[1] == 'l' && q[2] == 'r');
  if (c == 'r')
    return mn == 3 && q[1] == 'e' && q[2] == 't';
  if (c == 'c' || c == 't')   // cbz、cbnz、tbz、tbnz
    return mn >= 3 && q[1] == 'b' && (q[2] == 'z' || q[2] == 'n');
  return false;
}

// 区切りの間の n 行を並べ替えて書く。term は後ろの区切りの行（命令でなければ NULL）。
// 2 行までは並べ替えても速くならないので、読み解かずにそのまま書く
static void sch_block(const char **lines, const int *lens, const IrRec **rps, int n, const char *term, int tlen,
                      FILE *out) {
  if (n <= 2) {
    for (int i = 0; i < n; i++)
      sch_put_rec(rps[i], lines[i], lens[i], out);
    return;
  }
  SchIns ins[SCH_MAX + 1];
  for (int i = 0; i < n; i++) {
    sch_parse(&ins[i], lines[i], lens[i]);
    ins[i].rec = rps[i];
  }
  SchIns tin, *tp = NULL;
  if (term) {
    sch_parse(&tin, term, tlen);
    tp = &tin;
  }
  // 読み解いて区切りとわかった命令（表にない・sp を書くなど）でも分ける
  int start = 0;
  for (int i = 0; i < n; i++) {
    if (!ins[i].fixed)
      continue;
    sch_region(ins + start, i - start, &ins[i], out);
    sch_put_rec(rps[i], lines[i], lens[i], out);
    start = i + 1;
  }
  sch_region(ins + start, n - start, tp, out);
}

// 行の並び（ir_*.c の記録 IrRec。s と len）を並べ替えて out に書く
void sch_lines(const IrRec *recs, int nrec, FILE *out) {
  const char *lines[SCH_MAX];
  int lens[SCH_MAX];
  const IrRec *rps[SCH_MAX];
  int n = 0;
  bool fixed = false, free_label = false;
  for (int ri = 0; ri < nrec; ri++) {
    int l = recs[ri].len;
    const char *line = recs[ri].s;
    const char *q = line;
    int ql = l;
    sch_trim(&q, &ql);
    if (ql == 1 && (q[0] == SCH_FIXED_BEGIN[0] || q[0] == SCH_FIXED_END[0])) {
      sch_block(lines, lens, rps, n, NULL, 0, out);
      n = 0;
      fixed = q[0] == SCH_FIXED_BEGIN[0];
      continue;
    }
    if (ql == 1 && q[0] == SCH_FREE_LABEL[0]) {
      free_label = true;
      continue;
    }
    if (fixed) {
      sch_put_rec(&recs[ri], line, l, out);
      continue;
    }
    if (free_label && ql > 0 && q[ql - 1] == ':') {
      // どこからも飛んでこないラベル: 区切りにせず、すぐ書く（置き場所は意味を持たない）
      free_label = false;
      sch_put_rec(&recs[ri], line, l, out);
      continue;
    }
    free_label = false;
    if (sch_cheap_boundary(q, ql)) {
      bool insn = ql > 0 && q[0] != '.' && q[ql - 1] != ':';
      sch_block(lines, lens, rps, n, insn ? line : NULL, l, out);
      sch_put_rec(&recs[ri], line, l, out);
      n = 0;
      continue;
    }
    lines[n] = line;
    lens[n] = l;
    rps[n] = &recs[ri];
    if (++n == SCH_MAX) {
      sch_block(lines, lens, rps, n, NULL, 0, out);
      n = 0;
    }
  }
  sch_block(lines, lens, rps, n, NULL, 0, out);
}
