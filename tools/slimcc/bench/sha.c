// 32 ビットの回転とビットごとの演算: SHA-256 の形（定数は本物ではない。2026-12-22）
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#define R(x,n) ((x)>>(n)|(x)<<(32-(n)))
static uint32_t K[64],H[8];
static void block(const uint8_t *p){uint32_t w[64],a=H[0],b=H[1],c=H[2],d=H[3],e=H[4],f=H[5],g=H[6],h=H[7];
for(int i=0;i<16;i++)w[i]=(uint32_t)p[4*i]<<24|p[4*i+1]<<16|p[4*i+2]<<8|p[4*i+3];
for(int i=16;i<64;i++){uint32_t s0=R(w[i-15],7)^R(w[i-15],18)^w[i-15]>>3,s1=R(w[i-2],17)^R(w[i-2],19)^w[i-2]>>10;w[i]=w[i-16]+s0+w[i-7]+s1;}
for(int i=0;i<64;i++){uint32_t t1=h+(R(e,6)^R(e,11)^R(e,25))+((e&f)^(~e&g))+K[i]+w[i],t2=(R(a,2)^R(a,13)^R(a,22))+((a&b)^(a&c)^(b&c));h=g;g=f;f=e;e=d+t1;d=c;c=b;b=a;a=t1+t2;}
H[0]+=a;H[1]+=b;H[2]+=c;H[3]+=d;H[4]+=e;H[5]+=f;H[6]+=g;H[7]+=h;}
int main(void){uint8_t b[64];for(int i=0;i<64;i++){K[i]=i*2654435761u;b[i]=i;}for(int i=0;i<60000;i++){b[0]=i;block(b);}printf("%08x %08x\n",H[0],H[7]);}
