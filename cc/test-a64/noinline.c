// noinline をどこに書いても展開しない（呼び出しが 6 つ残る。2026-12-23。それまでは読み捨てていた。run.sh の 8m）
#define NI __attribute__((noinline))
#define B {return c+1;}
NI static int p1(int c)B
static NI int p2(int c)B
static int NI p3(int c)B
static int p4(int c) NI;
static int p4(int c)B
[[gnu::noinline]] static int p5(int c)B
static __attribute__((__noinline__)) inline int p6(int c)B
int f1(int s){return p1(s);} int f2(int s){return p2(s);} int f3(int s){return p3(s);} int f4(int s){return p4(s);} int f5(int s){return p5(s);} int f6(int s){return p6(s);}
#if !__has_attribute(noinline)
#error
#endif
