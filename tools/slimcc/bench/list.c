// slimcc の出すコードの速さを測るベンチマーク: 連結リストをたどる（ポインタの読み出しと浮動小数点）（tools/slimcc/appbench.sh）
#include <stdio.h>
#include <stdlib.h>
struct P{struct P*next;double x,y,vx,vy;int id;};
int main(void){int n=200000;struct P*h=0;for(int i=0;i<n;i++){struct P*p=malloc(sizeof*p);p->x=i;p->y=-i;p->vx=1.5;p->vy=0.5;p->id=i;p->next=h;h=p;}
double s=0;for(int r=0;r<100;r++)for(struct P*p=h;p;p=p->next){p->x+=p->vx;p->y+=p->vy;if(p->id&1)s+=p->x;}printf("%.6g\n",s);return 0;}
