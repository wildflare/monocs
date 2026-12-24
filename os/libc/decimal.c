// 正確な 10 進の桁の並び（decimal.h）: 2 のべき乗の掛け算・割り算を桁の上で行い、偶数への丸めをする。
// Go の strconv の decimal.go と同じ考え方

#include <string.h>
#include "decimal.h"

_Thread_local Decimal dec;

void dec_trim(void) {
  while (dec.nd > 0 && dec.d[dec.nd - 1] == 0)
    dec.nd--;
  if (dec.nd == 0)
    dec.dp = 0;
}

// 128 ビットの整数を入れる
void dec_set(uint64_t hi, uint64_t lo) {
  uint8_t tmp[40];
  int n = 0;
  while (hi || lo) {
    // (hi:lo) を 10 で割る
    uint64_t rh = hi % 10;
    hi /= 10;
    // 余り rh × 2^64 + lo を 10 で割る（2^64 = 10 × 1844674407370955161 + 6）
    uint64_t q1 = lo / 10, r1 = lo % 10;
    uint64_t t = rh * 6 + r1;
    lo = rh * 1844674407370955161ULL + q1 + t / 10;
    tmp[n++] = t % 10;
  }
  dec.nd = n;
  dec.dp = n;
  dec.trunc = false;
  for (int i = 0; i < n; i++)
    dec.d[i] = tmp[n - 1 - i];
  dec_trim();
}

// 2^k を掛ける（k は 1〜60）。右の桁から計算し、増える桁（20 桁以内）の分だけ後ろから書く
static void dec_lshift(int k) {
  int end = dec.nd + 20;
  int w = end;
  uint64_t n = 0;
  for (int r = dec.nd - 1; r >= 0; r--) {
    n += (uint64_t)dec.d[r] << k;
    uint64_t q = n / 10;
    dec.d[--w] = n - q * 10;
    n = q;
  }
  while (n) {
    uint64_t q = n / 10;
    dec.d[--w] = n - q * 10;
    n = q;
  }
  int len = end - w;
  memmove(dec.d, dec.d + w, len);
  dec.dp += len - dec.nd;
  dec.nd = len;
  dec_trim();
}

// 2^k で割る（k は 1〜60）。左の桁から割っていく
static void dec_rshift(int k) {
  int r = 0, w = 0;
  uint64_t n = 0;
  for (; n >> k == 0; r++) {
    if (r >= dec.nd) {
      if (n == 0) {
        dec.nd = 0;
        dec.dp = 0;
        return;
      }
      while (n >> k == 0) {
        n *= 10;
        r++;
      }
      break;
    }
    n = n * 10 + dec.d[r];
  }
  dec.dp -= r - 1;
  uint64_t mask = (1ULL << k) - 1;
  for (; r < dec.nd; r++) {
    uint64_t c = n >> k;
    n &= mask;
    dec.d[w++] = c;
    n = n * 10 + dec.d[r];
  }
  while (n) {
    uint64_t c = n >> k;
    n &= mask;
    if (w < MAX_DIGITS)
      dec.d[w++] = c;
    else if (c)
      dec.trunc = true;
    n *= 10;
  }
  dec.nd = w;
  dec_trim();
}

void dec_shift(int k) {
  while (k > 0) {
    int s = k > 60 ? 60 : k;
    dec_lshift(s);
    k -= s;
  }
  while (k < 0) {
    int s = -k > 60 ? 60 : -k;
    dec_rshift(s);
    k += s;
  }
}

// nd 桁に丸めるとき、切り上げるか（偶数への丸め）
bool dec_round_up(int nd) {
  if (nd < 0 || nd >= dec.nd)
    return false;
  if (dec.d[nd] == 5 && nd + 1 == dec.nd) {
    // ちょうど半分
    if (dec.trunc)
      return true;
    return nd > 0 && dec.d[nd - 1] % 2 != 0;
  }
  return dec.d[nd] >= 5;
}

// 先頭から nd 桁に丸める（nd が 0 以下なら、10^dp の位で丸める）
void dec_round(int nd) {
  if (nd < 0) {
    dec.nd = 0;
    return;
  }
  if (nd >= dec.nd)
    return;
  if (dec_round_up(nd)) {
    int i = nd - 1;
    for (; i >= 0; i--) {
      if (dec.d[i] < 9) {
        dec.d[i]++;
        dec.nd = i + 1;
        return;
      }
    }
    // すべて 9 だった: 1 になり、小数点が 1 つ右へ
    dec.d[0] = 1;
    dec.nd = 1;
    dec.dp++;
    return;
  }
  dec.nd = nd;
  dec_trim();
}
