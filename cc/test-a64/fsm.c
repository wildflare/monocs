// 数を読む状態機械。どの状態の次も決まっているので、switch を通らずに飛ぶようになる（ir_fsm.c。run.sh の 8E）
enum { START, SIGN, INT, DOT, FRAC, BAD };

int scan(const char *p) {
  int s = START;
  for (; *p && s != BAD; p++) {
    int digit = (*p >= '0') & (*p <= '9') ? 1 : 0;
    switch (s) {
    case START:
      if (digit) s = INT;
      else if (*p == '-') s = SIGN;
      else s = BAD;
      break;
    case SIGN: s = digit ? INT : BAD; break;
    case INT:
      if (*p == '.') s = DOT;
      else if (!digit) s = BAD;
      break;
    case DOT:
      if (digit) s = FRAC;
      else s = BAD;
      break;
    case FRAC:
      if (!digit) s = BAD;
      break;
    case BAD: return -1;
    }
  }
  return s;
}
