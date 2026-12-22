// 小さな構造体（float x, y, z）を値で受け渡しする計算: 球への光線（2026-12-22）
#include <math.h>
#include <stdio.h>
typedef struct{float x,y,z;}V;static V add(V a,V b){return(V){a.x+b.x,a.y+b.y,a.z+b.z};}static V sub(V a,V b){return(V){a.x-b.x,a.y-b.y,a.z-b.z};}static V mul(V a,float k){return(V){a.x*k,a.y*k,a.z*k};}static float dot(V a,V b){return a.x*b.x+a.y*b.y+a.z*b.z;}static V norm(V a){return mul(a,1/sqrtf(dot(a,a)));}
typedef struct{V c;float r;}S;static S sp[4]={{{0,0,5},1},{{2,0,6},1},{{-2,0,4},1},{{0,-101,5},100}};
static float hit(V o,V d,int*id){float best=1e9f;for(int i=0;i<4;i++){V oc=sub(o,sp[i].c);float b=dot(oc,d),c=dot(oc,oc)-sp[i].r*sp[i].r,q=b*b-c;if(q>0){float t=-b-sqrtf(q);if(t>0.001f&&t<best){best=t;*id=i;}}}return best;}
int main(void){long s=0;for(int y=0;y<240;y++)for(int x=0;x<320;x++){V d=norm((V){(x-160)/160.f,(120-y)/160.f,1}),o={0,0,0};float k=1,c=0;for(int b=0;b<3;b++){int id=0;float t=hit(o,d,&id);if(t>1e8f){c+=k*(d.y+1)*0.5f;break;}V p=add(o,mul(d,t)),n=norm(sub(p,sp[id].c));c+=k*0.3f*fabsf(n.y);k*=0.5f;d=sub(d,mul(n,2*dot(d,n)));o=p;}s+=(int)(c*255);}printf("%ld\n",s/100);} // 積和にまとめると下の桁が変わる
