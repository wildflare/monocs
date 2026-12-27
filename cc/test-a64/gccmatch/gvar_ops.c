#include <stdlib.h>
#include <stdio.h>
struct S {int a, b; long c; char d[5];} g = {1,2,3,{4,5,6,7,8}}; static double gd = 2.5; float gf = 1.5f; _Alignas(16) int gi[4]={1,2,3,4}; short gs = -3; extern int zz; int zz = 9;
long cnt(long n){long s=0; while(n--) s+=n; return s;}
int cnti(int n){int s=0; while(n--) s+=n*3; return s;}
unsigned cntu(unsigned n){unsigned s=0; do {s+=n^5;} while(n--); return s;}
unsigned char cntb(unsigned char n){unsigned s=0; while(n--) s+=n^5; return s;}
int d(int a,int b){int c=a-b; if(c<0) return c*3; if (c == 4) return 77; return c;}
int e(int a,int b){int c=a-b; if(c<=0) return 5; return c;} int e2(int a){int c=a+7; if(c>0) return c; return -c*2;}
long ff(int x){return (long)x<<16;} unsigned long fg(unsigned x){return (unsigned long)x<<5;} long fh(short x){return (long)x<<7;}
int bf(int x){return (x>>16)&127;} int bg(unsigned x){return (x>>28)&15;} int bh(int x){return (x>>28)&31;} long bi(long x){return (x>>30)&0xffff;} int bj(unsigned x){return (x>>20)&0xffff;}
int main(){ printf("%ld %d %u %d\n",cnt(10),cnti(11),cntu(12),cntb(200)); printf("%d %d %d %d %d %d %d\n",d(3,9),d(9,5),d(8,1),e(1,2),e(5,2),e2(-9),e2(1));
printf("%ld %lu %ld %ld\n",ff(-5),fg(-5),fh(-5),ff(70000)); for(int k=0;k<4;k++){int x=(int[]){-1,0x12345678,-77777777,1}[k]; printf("%d %d %d %ld %d\n",bf(x),bg(x),bh(x),bi(x*1234567L),bj(x));}
g.b+=5; g.c++; g.d[3]=9; gd*=2; gf+=1; gi[2]=gs--; printf("%d %d %ld %d %g %g %d %d %d\n",g.a,g.b,g.c,g.d[3],gd,gf,gi[2],gs,zz);
printf("%d %d %ld %lld\n",abs(-5),abs(7),labs(-1L<<40),llabs(3)); return 0;}
