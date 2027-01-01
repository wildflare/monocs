#include <stdio.h>
__attribute__((noinline)) int f(int *i, float *p){*i=1;*p=2;return *i;}
int main(void){int x;puts("head");printf("%d\n",f(&x,(float*)&x));return 0;}
