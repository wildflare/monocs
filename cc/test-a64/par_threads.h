// 手分けのコンパイル（cc/gen_jobs.c）を、スレッドで動かす（slimcc-jit・slimcc-abort・slimcc-leak）。_GNU_SOURCE の後で読む
#pragma once
#include "../libslimcc.h"
#include <pthread.h>
#include <sched.h>
#include <stdlib.h>
#include <unistd.h>

// 手分けのコンパイル（libslimcc.h の slimcc_par_*）: SLIMCC_THREADS=N で、N 本のスレッドで。SLIMCC_JITTER=種 なら、関数ごとに
// でたらめな時間を待って、順番をずらす（出すコードが変わらないことの試験）
static pthread_t par_th[16];
static int par_n;
static void (*par_fn)(void *);
static void *par_arg;
static _Atomic unsigned jitter;

static void *par_main(void *arg) {
  (void)arg;
  slimcc_progress();
  par_fn(par_arg);
  return NULL;
}

int slimcc_par_start(void (*fn)(void *), void *arg, int max) {
  const char *s = getenv("SLIMCC_THREADS");
  int n = s ? atoi(s) - 1 : 0;
  par_fn = fn;
  par_arg = arg;
  for (par_n = 0; par_n < n && par_n < max && par_n < 16; par_n++)
    if (pthread_create(&par_th[par_n], NULL, par_main, NULL))
      break;
  return par_n;
}

void slimcc_par_wait(void) {
  for (int i = 0; i < par_n; i++)
    pthread_join(par_th[i], NULL);
}

bool slimcc_par_pause(void) {
  sched_yield();
  return true;
}

void slimcc_progress(void) {
  static const char *_Atomic seed;
  static _Atomic bool init;
  if (!init) {
    seed = getenv("SLIMCC_JITTER");
    jitter = seed ? (unsigned)atoi(seed) * 2654435761u : 0;
    init = true;
  }
  if (!seed)
    return;
  unsigned x = jitter = jitter * 1103515245u + 12345u;
  if ((x >> 16) % 4 == 0)
    usleep((x >> 18) % 400);
}

// glibc がスレッドごとに取っておくもの（片付けない）を、先に取らせる（slimcc-leak）
static inline void par_warm_wait(void *arg) {
  pthread_barrier_wait(arg);
}

static inline void par_warm(void) {
  pthread_barrier_t b;
  const char *s = getenv("SLIMCC_THREADS");
  if (!s || atoi(s) < 2)
    return;
  pthread_barrier_init(&b, NULL, atoi(s));
  slimcc_par_start(par_warm_wait, &b, 16);
  pthread_barrier_wait(&b);
  slimcc_par_wait();
  pthread_barrier_destroy(&b);
}
