// 表引きの switch に戻る分岐が、振り分けの写しになるか（ir_dispatch.c。run.sh の 8I で br の数を数える）
int run(const unsigned char *pc, int a) {
  for (;;) {
    switch (*pc++) {
    case 0: a += *pc++; break;
    case 1: a -= 3; break;
    case 2: a *= 5; break;
    case 3: a ^= a >> 3; break;
    case 4: a = -a; break;
    case 5: if (a < 0) pc += 2; break;
    case 6: a <<= 1; break;
    case 7: return a;
    }
  }
}
