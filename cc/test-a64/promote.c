// 出るコードの形を見る（run.sh の 8F）: crc は比べ・csel・uxtb なし（ir_select_chain・ir_counter_max）、mul はいちばん内側のループに
// 掛け算が 1 つ（積和）だけで、書き込みはループの外（ir_promote・ir_sr_wmul）
unsigned short crc(unsigned char d, unsigned short c) {
  unsigned char carry;
  for (unsigned char i = 0; i < 8; i++) {
    unsigned char b = (d & 1) ^ ((unsigned char)c & 1);
    d >>= 1;
    if (b == 1) { c ^= 0x4002; carry = 1; }
    else carry = 0;
    c >>= 1;
    if (carry) c |= 0x8000;
    else c &= 0x7fff;
  }
  return c;
}

void mul(unsigned N, int *c, const short *a, const short *b, unsigned i, unsigned j) {
  c[i * N + j] = 0;
  for (unsigned k = 0; k < N; k++)
    c[i * N + j] += a[i * N + k] * b[k * N + j];
}
