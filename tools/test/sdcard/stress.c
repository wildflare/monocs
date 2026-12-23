// 書いた直後の読み出しを繰り返す（ほかの 2 コアは計算し続ける）。stress 秒 種。一時ファイル /tmp/sds0〜3 に、1 分で約 250MB 書く
#include <fcntl.h>
#include <monocs.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <pthread.h>
static volatile int stop;
static void *burn(void *a) { static double m[2][4096]; double *p = m[(long)a], s = 1; while (!stop) for (int i = 0; i < 4096; i++) { p[i] = p[i] * 0.999 + s * 1.0001; s = p[i] / (s + 1.5); } return 0; }
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }
static uint64_t x;
static uint32_t rnd(void) { x ^= x << 13; x ^= x >> 7; x ^= x << 17; return x >> 20; }
static char w[2 << 20], b[512 * 1024];
int main(int c, char **v) {
  pthread_t th[2]; for (long i = 0; i < 2; i++) pthread_create(&th[i], 0, burn, (void *)i);
  double end = now() + atof(v[1]), slow = 0; x = 88172645463325252ULL + atoi(v[2]) * 7919;
  long wr = 0, rd = 0, bad = 0, hist[6] = {0};
  for (size_t i = 0; i < sizeof w; i++) w[i] = rnd();
  for (int n = 0; now() < end; n++) {
    char name[40]; sprintf(name, "/tmp/sds%d", n % 4);
    int fd = open(name, O_CREAT | O_TRUNC | O_WRONLY, 0644); size_t len = 4096 + rnd() % (sizeof w - 4096);
    write(fd, w, len); if (rnd() & 1) fsync(fd); close(fd); if (rnd() & 1) monocs_disk_sync(1); wr += len;
    if (rnd() % 3 == 0) usleep(rnd() % 30000);
    for (int k = 0; k < 24; k++) {
      uint32_t s = k % 6 == 0 ? 4766976 : k % 6 == 1 ? 3962304 : 200000 + rnd() % 6000000;
      static const int cnt[] = {128, 128, 128, 1, 8, 64, 1000}; int m = cnt[rnd() % 7];
      double a = now(); if (monocs_disk_read(s, m, b)) bad++; double d = (now() - a) * 1e3; rd++;
      if (d > slow) slow = d;
      hist[d < 5 ? 0 : d < 10 ? 1 : d < 30 ? 2 : d < 100 ? 3 : d < 400 ? 4 : 5]++;
    }
  }
  for (int i = 0; i < 4; i++) { char name[40]; sprintf(name, "/tmp/sds%d", i); unlink(name); }
  printf("wrote %ld MB, %ld reads, %ld failed, slowest %.1f ms; <5:%ld <10:%ld <30:%ld <100:%ld <400:%ld more:%ld\n", wr >> 20, rd, bad, slow, hist[0], hist[1], hist[2], hist[3], hist[4], hist[5]);
  stop = 1; for (int i = 0; i < 2; i++) pthread_join(th[i], 0);
  return 0;
}
