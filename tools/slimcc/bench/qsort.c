// slimcc の出すコードの速さを測るベンチマーク: クイックソート（再帰と比べ）（tools/slimcc/appbench.sh）
#include <stdio.h>
#include <stdlib.h>
static void qs(int *a,int lo,int hi){while(lo<hi){int p=a[(lo+hi)/2],i=lo,j=hi;while(i<=j){while(a[i]<p)i++;while(a[j]>p)j--;if(i<=j){int t=a[i];a[i]=a[j];a[j]=t;i++;j--;}}if(j-lo<hi-i){qs(a,lo,j);lo=i;}else{qs(a,i,hi);hi=j;}}}
int main(void){int n=1000000;int *a=malloc(n*sizeof(int));unsigned x=1;for(int r=0;r<3;r++){for(int i=0;i<n;i++){x=x*1103515245+12345;a[i]=x>>8;}qs(a,0,n-1);}
long s=0;for(int i=0;i<n;i+=1000)s+=a[i];printf("%ld\n",s);return 0;}
