// slimcc の出すコードの速さを測るベンチマーク: 行列の掛け算（2 次元配列、積和）（tools/slimcc/appbench.sh）
#include <stdio.h>
#define N 200
static double a[N][N], b[N][N], c[N][N];
int main(void){for(int i=0;i<N;i++)for(int j=0;j<N;j++){a[i][j]=i*0.5+j;b[i][j]=i-j*0.25;}
for(int r=0;r<3;r++)for(int i=0;i<N;i++)for(int j=0;j<N;j++){double s=0;for(int k=0;k<N;k++)s+=a[i][k]*b[k][j];c[i][j]=s;}
double t=0;for(int i=0;i<N;i++)t+=c[i][i];printf("%.6g\n",t);return 0;}
