// SD カードの読むだけの検査: scan 始め 終わり（セクタ。1 回 150 秒まで）。読めない所は 1 セクタずつ絞る
#include <monocs.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }
static char b[256 * 1024];
int main(int c, char **v) {
  uint32_t s = atoi(v[1]), e = atoi(v[2]), start = s; int bad = 0; double t0 = now(), slow = 0; uint32_t slow_at = 0;
  for (; s < e && now() - t0 < 150 && bad < 40; s += 504) {
    double a = now(); int r = monocs_disk_read(s, 504, b); double d = (now() - a) * 1e3;
    if (!r) { if (d > slow) slow = d, slow_at = s; if (d > 60) printf("slow %u: %.0f ms\n", (unsigned)s, d); continue; }
    for (uint32_t q = s; q < s + 504; q += 8) if (monocs_disk_read(q, 8, b))
      for (uint32_t k = q; k < q + 8; k++) if (monocs_disk_read(k, 1, b)) printf("bad sector %u\n", (unsigned)k), bad++;
  }
  printf("scanned %u..%u (%.0f s), %d bad, slowest good %.0f ms at %u\n", (unsigned)start, (unsigned)s, now() - t0, bad, slow, (unsigned)slow_at);
  return 0;
}
