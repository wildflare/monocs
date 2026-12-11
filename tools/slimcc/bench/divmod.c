// slimcc の出すコードの速さを測るベンチマーク: 割り算と余り（10 進の桁の和、ユークリッドの互除法）（tools/slimcc/appbench.sh）
#include <stdio.h>
int main(void){unsigned long s=0;for(unsigned i=1;i<20000000;i++){unsigned v=i;while(v){s+=v%10;v/=10;}}
long g=0;for(int a=1;a<3000;a++)for(int b=1;b<300;b++){int x=a,y=b;while(y){int t=x%y;x=y;y=t;}g+=x;}
printf("%lu %ld\n",s,g);return 0;}
