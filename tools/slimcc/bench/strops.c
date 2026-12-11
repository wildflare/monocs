// slimcc の出すコードの速さを測るベンチマーク: 文字列の処理（1 文字ずつの分岐）（tools/slimcc/appbench.sh）
#include <stdio.h>
#include <string.h>
static int wc(const char*s){int n=0,in=0;for(;*s;s++){int sp=*s==' '||*s=='\n';if(!sp&&!in)n++;in=!sp;}return n;}
int main(void){static char buf[1<<16];for(int i=0;i<(1<<16)-1;i++)buf[i]="hello world foo\nbar baz"[i%23];
long t=0;for(int r=0;r<300;r++){t+=wc(buf);for(char*p=buf;*p;p++)if(*p>='a'&&*p<='z')*p^=32;}printf("%ld\n",t);return 0;}
