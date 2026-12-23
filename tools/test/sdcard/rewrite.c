// 読めない所に書き直すと読めるようになるかを調べる（空きのクラスタだけに書く）
//   rewrite w 種 クラスタ...   前の状態を読み、模様を書いて 3 回読み直す
//   rewrite r 種 クラスタ...   前に w で書いた模様が残っているかだけを読む
// 1 クラスタずつファイルシステムを独り占めし、その間に FAT が空きであることを確かめてから書く
#include <monocs.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define L(p) (*(uint32_t *)(p))
#define H(p) (*(uint16_t *)(p))
static uint8_t s0[512] __attribute__((aligned(8)));
static uint32_t w[64 * 128], b[64 * 128];
static void fill(uint32_t sec, uint32_t seed) {
  uint64_t x = (uint64_t)sec << 20 ^ seed * 2654435761u ^ 88172645463325252ULL;
  for (int i = 0; i < 64 * 128; i++) { x ^= x << 13; x ^= x >> 7; x ^= x << 17; w[i] = (uint32_t)x; }
}
static const char *check(uint32_t sec) {
  if (monocs_disk_read(sec, 64, b)) return "FAILS";
  return memcmp(w, b, sizeof w) ? "DIFFERS" : "ok";
}
int main(int c, char **v) {
  if (c < 4) { printf("usage: rewrite w|r SEED CLUSTER...\n"); return 2; }
  if (monocs_disk_read(0, 1, s0)) return 1;
  uint32_t part = H(s0 + 454) | (uint32_t)H(s0 + 456) << 16;
  if (monocs_disk_read(part, 1, s0)) return 1;
  uint32_t spc = s0[13], fat = part + H(s0 + 14), fsz = L(s0 + 36), data = fat + s0[16] * fsz;
  uint32_t end = part + L(s0 + 32), seed = atoi(v[2]);
  if (memcmp(s0 + 82, "FAT32", 5) || spc != 64) { printf("not the expected FAT32\n"); return 1; }
  int bad = 0;
  for (int i = 3; i < c; i++) {
    uint32_t cl = atoi(v[i]), sec = data + (cl - 2) * spc;
    if (cl < 2 || sec + spc > end) { printf("cluster %u: out of range\n", (unsigned)cl); continue; }
    fill(sec, seed);
    monocs_fs_repair_begin();
    int r = monocs_disk_read(fat + cl / 128, 1, s0);
    uint32_t e = r ? 1 : L(s0 + cl % 128 * 4) & 0x0FFFFFFF;
    const char *was = "", *a[3] = {"-", "-", "-"}; int wr = 0;
    if (!e && v[1][0] == 'w') {
      was = monocs_disk_read(sec, 64, b) ? "FAILS" : "ok";
      wr = monocs_disk_write(sec, 64, w);
      for (int k = 0; k < 3; k++) a[k] = check(sec);
    } else if (!e) a[0] = check(sec);
    monocs_fs_repair_end();
    if (e) { printf("cluster %u: in use, skipped\n", (unsigned)cl); continue; }
    if (v[1][0] == 'w') printf("cluster %u (sector %u): before %s, write %s, after %s %s %s\n", (unsigned)cl, (unsigned)sec, was, wr ? "FAILS" : "ok", a[0], a[1], a[2]);
    else printf("cluster %u (sector %u): %s\n", (unsigned)cl, (unsigned)sec, a[0]);
    bad += wr || strcmp(a[0], "ok");
  }
  printf("%d bad\n", bad);
  return bad != 0;
}
