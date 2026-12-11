// slimcc の出すコードの速さを測るベンチマーク: マンデルブロ集合（浮動小数点と分岐）（tools/slimcc/appbench.sh）
#include <stdio.h>
int main(void){int cnt=0;for(int y=0;y<600;y++)for(int x=0;x<800;x++){double cr=x/400.0-2,ci=y/300.0-1,zr=0,zi=0;int i=0;while(i<200&&zr*zr+zi*zi<4){double t=zr*zr-zi*zi+cr;zi=2*zr*zi+ci;zr=t;i++;}cnt+=i;}printf("%d\n",cnt);return 0;}
