// 定数での余り: ライフゲーム（端は反対側へ。2026-12-22）
#include <stdio.h>
#include <string.h>
#define W 256
#define H 128
static unsigned char a[H][W],b[H][W];
int main(void){for(int y=0;y<H;y++)for(int x=0;x<W;x++)a[y][x]=(x*y+x/3+y/5)%3==0;for(int g=0;g<60;g++){for(int y=0;y<H;y++)for(int x=0;x<W;x++){int n=0;for(int dy=-1;dy<=1;dy++)for(int dx=-1;dx<=1;dx++)if(dx||dy)n+=a[(y+dy+H)%H][(x+dx+W)%W];b[y][x]=n==3||(a[y][x]&&n==2);}memcpy(a,b,sizeof a);}int s=0;for(int y=0;y<H;y++)for(int x=0;x<W;x++)s+=a[y][x];printf("%d\n",s);}
