#include <stdio.h>
#include <stdlib.h>
#include <errno.h>
#include <unistd.h>
#include <getopt.h>
#include <ctype.h>
extern int tab[], big; extern const char *const names[]; extern struct { char c; short s; long l; double d; } mix; extern _Thread_local int tl;
extern int none __attribute__((weak)); int nofn(void) __attribute__((weak)); extern int (*const fns[])(int);
int main(int argc, char **argv) {
  int s = 0; for (int i = 0; i < 1000; i++) s += tab[i] * i;
  big += s; mix.l = big; mix.c = 'x'; mix.s = -3; mix.d = 1.5; tl += 4; errno = 0; if (chdir("/nope") < 0) s = errno;
  printf("%d %d %s %s %c %d %ld %g %d\n", s, big, names[0], names[2], mix.c, mix.s, mix.l, mix.d, tl);
  printf("%d %d %d %d\n", &none == 0, nofn == 0, fns[0]('a'), fns[1](-7));
  char *av[] = {"p", "-a", "-b", "v", "rest", 0}; int c; while ((c = getopt(5, av, "ab:")) != -1) printf("%c %s %d\n", c, optarg ? optarg : "-", optind);
  fprintf(stdout, "%d %d\n", isalpha('q') != 0, environ != 0); int *volatile np = &none; printf("before\n"); fflush(stdout); return *np; }
