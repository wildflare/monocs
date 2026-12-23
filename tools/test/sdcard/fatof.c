// セクタの番号から、FAT32 のクラスタと、使っているか・今読めるかを調べる: fatof セクタ...
#include <monocs.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#define L(p) (*(uint32_t *)(p))
#define H(p) (*(uint16_t *)(p))
static uint8_t b[512] __attribute__((aligned(8)));
int main(int c, char **v) {
  monocs_disk_read(0, 1, b); uint32_t part = H(b + 454) | (uint32_t)H(b + 456) << 16; monocs_disk_read(part, 1, b);
  uint32_t spc = b[13], fat = part + H(b + 14), fsz = H(b + 36) | (uint32_t)H(b + 38) << 16, data = fat + b[16] * fsz;
  printf("partition %u, data %u, %u sectors/cluster\n", (unsigned)part, (unsigned)data, (unsigned)spc);
  for (int i = 1; i < c; i++) { uint32_t s = atoi(v[i]), cl = (s - data) / spc + 2;
    monocs_disk_read(fat + cl / 128, 1, b); uint32_t e = L(b + cl % 128 * 4) & 0x0FFFFFFF;
    double t = 0; int r = monocs_disk_read(s, 1, b); (void)t;
    printf("sector %u: cluster %u, FAT %07x (%s), read now: %s\n", (unsigned)s, (unsigned)cl, (unsigned)e, e ? "in use" : "free", r ? "FAILS" : "ok"); }
  return 0;
}
