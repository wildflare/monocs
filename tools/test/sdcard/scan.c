// SD カードの読むだけの検査: scan 始め 終わり [刻み]（セクタ。1 回 150 秒まで）
// 504 セクタずつ読む。刻みを 4032 にすると 8 分の 1 の抜き取り。読めない所は 63 セクタごとに絞る（1 か所の失敗に 2 秒かかる）
#include <monocs.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }
static char b[256 * 1024];
int main(int c, char **v) {
  if (c < 3) { printf("usage: scan START END [STEP]\n"); return 2; }
  uint32_t s = atoi(v[1]), e = atoi(v[2]), step = c > 3 ? atoi(v[3]) : 504, start = s;
  long n = 0, badn = 0, slown = 0; double t0 = now(), slow = 0;
  for (; s + 504 <= e && now() - t0 < 150; s += step) {
    double a = now(); int r = monocs_disk_read(s, 504, b); double d = (now() - a) * 1e3; n++;
    if (!r) { if (d > slow) slow = d; if (d > 60) slown++, printf("slow %u: %.0f ms\n", (unsigned)s, d); continue; }
    badn++;
    for (uint32_t q = s; q < s + 504; q += 63) if (monocs_disk_read(q, 63, b)) printf("bad %u..%u\n", (unsigned)q, (unsigned)q + 62);
  }
  printf("scanned %u..%u step %u: %ld reads, %ld bad, %ld slow, slowest good %.0f ms, %.0f s\n", (unsigned)start, (unsigned)s, (unsigned)step, n, badn, slown, slow, now() - t0);
  return 0;
}
