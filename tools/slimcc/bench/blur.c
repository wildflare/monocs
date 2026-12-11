// slimcc の出すコードの速さを測るベンチマーク: 2 次元配列の 5 点の平均（整数、ループの中の番地）（tools/slimcc/appbench.sh）
#include <stdio.h>
#include <stdint.h>
#define W 640
#define H 480
static uint8_t a[H][W],b[H][W];
int main(void){for(int y=0;y<H;y++)for(int x=0;x<W;x++)a[y][x]=(x*y)^(x+y);
for(int r=0;r<30;r++){for(int y=1;y<H-1;y++)for(int x=1;x<W-1;x++)b[y][x]=(a[y-1][x]+a[y+1][x]+a[y][x-1]+a[y][x+1]+4*a[y][x])>>3;
for(int y=1;y<H-1;y++)for(int x=1;x<W-1;x++)a[y][x]=b[y][x];}
unsigned s=0;for(int y=0;y<H;y++)for(int x=0;x<W;x++)s=s*31+a[y][x];printf("%u\n",s);return 0;}
