#include <stdio.h>
int util(void);
#ifndef N
#define N 3
#endif
int main(void) { printf("%s %d %d\n", MSG, util(), N); return 0; }
