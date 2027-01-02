// 中間表現: 記録のオペランド（AOp）を作る・文字列にする

#include "../ir_int.h"

static const char *const cc_name[CC_NUM] = {"eq", "ne", "lt", "le", "gt", "ge", "lo", "ls", "hi", "hs",
                                      "mi", "ls", "gt", "ge", "pl"};

// レジスタの名前（文字列の出力を使う補助関数に渡すため。表の中の文字列なので消えない）
const char *ao_name(AOp o) {
  static const char *const wreg[] = {
    "w0",  "w1",  "w2",  "w3",  "w4",  "w5",  "w6",  "w7",  "w8",  "w9",  "w10",
    "w11", "w12", "w13", "w14", "w15", "w16", "w17", "w18", "w19", "w20", "w21",
    "w22", "w23", "w24", "w25", "w26", "w27", "w28", "w29", "w30", "wzr", "wsp",
  };
  if (o.c == 'x')
    return o.r == 31 ? "xzr" : o.r == 32 ? "sp" : xreg[o.r];
  if (o.c == 'w')
    return wreg[o.r];
  return freg(o.r, o.c == 's' ? 4 : o.c == 'd' ? 8 : 16);
}

// 文字列・10 進の数を b に書く（sprintf は picolibc の vfprintf を通って遅い）
static int ao_puts(char *b, const char *s) {
  int l = (int)strlen(s);
  memcpy(b, s, l);
  return l;
}

int ao_putd(char *b, int64_t v) {
  char d[24];
  int k = 0, n = 0;
  uint64_t u = v < 0 ? -(uint64_t)v : (uint64_t)v;
  do {
    d[k++] = '0' + u % 10;
    u /= 10;
  } while (u);
  if (v < 0)
    b[n++] = '-';
  while (k)
    b[n++] = d[--k];
  return n;
}

int ao_print(char *b, const AOp *o) {
  int n = 0;
  switch (o->kind) {
  case AO_REG:
    return ao_puts(b, ao_name(*o));
  case AO_IMM:
    b[n++] = '#';
    return n + ao_putd(b + n, o->imm);
  case AO_FZERO:
    return ao_puts(b, "#0.0");
  case AO_SHIFT:
    n = ao_puts(b, o->s);
    b[n++] = ' ';
    b[n++] = '#';
    return n + ao_putd(b + n, o->sh);
  case AO_COND:
    return ao_puts(b, cc_name[o->imm]);
  case AO_TEXT:
    return ao_puts(b, o->s);
  case AO_SYM:
    if (o->mode == AS_LO12)
      n = ao_puts(b, ":lo12:");
    else if (o->mode == AS_GOT)
      n = ao_puts(b, ":got:");
    else if (o->mode == AS_TPHI)
      n = ao_puts(b, ":tprel_hi12:");
    else if (o->mode == AS_TPLO)
      n = ao_puts(b, ":tprel_lo12_nc:");
    b[n++] = '"';
    n += ao_puts(b + n, o->s);
    b[n++] = '"';
    if (o->imm) {
      b[n++] = '+';
      n += ao_putd(b + n, o->imm);
    }
    return n;
  case AO_MEM: {
    b[n++] = '[';
    n += ao_puts(b + n, ao_name(aX(o->r)));
    switch (o->mode) {
    case AOM_OFF:
    case AOM_OFF0:
      if (o->imm || o->mode == AOM_OFF0) {
        n += ao_puts(b + n, ", #");
        n += ao_putd(b + n, o->imm);
      }
      b[n++] = ']';
      return n;
    case AOM_IDX:
    case AOM_IDXLSL:
      n += ao_puts(b + n, ", ");
      n += ao_puts(b + n, ao_name(aX(o->idx)));   // 31 は xzr（添字が定数 0 のとき）
      if (o->mode == AOM_IDXLSL) {
        n += ao_puts(b + n, ", lsl #");
        n += ao_putd(b + n, o->sh);
      }
      b[n++] = ']';
      return n;
    case AOM_IDXSX:
      n += ao_puts(b + n, ", ");
      n += ao_puts(b + n, ao_name(aWof(aX(o->idx))));
      n += ao_puts(b + n, ", sxtw");
      if (o->sh) {
        n += ao_puts(b + n, " #");
        n += ao_putd(b + n, o->sh);
      }
      b[n++] = ']';
      return n;
    case AOM_PRE:
      n += ao_puts(b + n, ", #");
      n += ao_putd(b + n, o->imm);
      return n + ao_puts(b + n, "]!");
    case AOM_POST:
      n += ao_puts(b + n, "], #");
      return n + ao_putd(b + n, o->imm);
    case AOM_LO12:
      n += ao_puts(b + n, ", :lo12:\"");
      n += ao_puts(b + n, o->s);
      b[n++] = '"';
      if (o->imm) {
        b[n++] = '+';
        n += ao_putd(b + n, o->imm);
      }
      b[n++] = ']';
      return n;
    case AOM_GOTLO:
      n += ao_puts(b + n, ", :got_lo12:\"");
      n += ao_puts(b + n, o->s);
      return n + ao_puts(b + n, "\"]");
    }
  }
  }
  internal_error();
}

// 型付きの記録を 1 行にする（タブから。改行なし）。長さを返す
int ir_rec_print(char *b, const IrRec *r) {
  int n = 0;
  b[n++] = '\t';
  int l = (int)strlen(r->mn);
  memcpy(b + n, r->mn, l);
  n += l;
  for (int i = 0; i < r->nop; i++) {
    if (i) {
      b[n++] = ',';
      b[n++] = ' ';
    } else {
      b[n++] = ' ';
    }
    n += ao_print(b + n, &r->op[i]);
  }
  b[n] = '\0';
  return n;
}
