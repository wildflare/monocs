// 書いて読み直して比べる（ほかの 2 コアは計算し続ける）: verify 秒 種。電源・Wi-Fi の条件を変えて、失敗の数を比べる
// 1 つ 24MB のファイルなので、読み直しはキャッシュ（4MB まで）ではなく SD カードから
#include <fcntl.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#define CH (256 * 1024)
#define NCH 96
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }
static volatile int stop;
static void *burn(void *a) {
  static double m[2][4096]; double *p = m[(long)a], s = 1;
  while (!stop) for (int i = 0; i < 4096; i++) { p[i] = p[i] * 0.999 + s * 1.0001; s = p[i] / (s + 1.5); }
  return 0;
}
static uint64_t w[CH / 8], b[CH / 8];
static void fill(uint64_t x) { for (int i = 0; i < CH / 8; i++) { x ^= x << 13; x ^= x >> 7; x ^= x << 17; w[i] = x; } }
int main(int c, char **v) {
  double end = now() + atof(v[1]); uint64_t seed = 88172645463325252ULL + atoi(v[2]) * 1000003ULL;
  pthread_t th[2]; for (long i = 0; i < 2; i++) pthread_create(&th[i], 0, burn, (void *)i);
  long mb = 0, werr = 0, rerr = 0, diff = 0;
  for (int n = 0; now() < end; n++) {
    char name[40]; sprintf(name, "/tmp/sdv%d", n % 6); unlink(name);
    int fd = open(name, O_CREAT | O_TRUNC | O_WRONLY, 0644);
    for (int k = 0; k < NCH; k++) { fill(seed + n * 1000 + k); if (write(fd, w, CH) != CH) werr++; }
    if (fsync(fd)) werr++; close(fd);
    fd = open(name, O_RDONLY);
    for (int k = 0; k < NCH; k++) {
      fill(seed + n * 1000 + k); lseek(fd, (off_t)k * CH, SEEK_SET);
      if (read(fd, b, CH) != CH) { rerr++; printf("read error: file %d chunk %d\n", n, k); } else if (memcmp(w, b, CH)) { diff++; printf("differs: file %d chunk %d\n", n, k); }
    }
    close(fd); mb += CH / 1024 * NCH / 1024;
  }
  for (int i = 0; i < 6; i++) { char name[40]; sprintf(name, "/tmp/sdv%d", i); unlink(name); }
  stop = 1; for (int i = 0; i < 2; i++) pthread_join(th[i], 0);
  printf("%ld MB written and read back: write errors %ld, read errors %ld, differences %ld\n", mb, werr, rerr, diff);
  return rerr || diff || werr;
}
