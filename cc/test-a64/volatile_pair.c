// volatile の書き込みは、となりの番地へのものでも 1 命令（stp）にまとめない・数を減らさない（周辺機器のレジスタ。2026-12-23）
// run.sh が -S の命令を数える: vN は str 2 つ（v2・v3 は 3 つ、v5 は 4 つ、v7 はループを 2 回分ずつ回すので 6 つ）で stp なし、n1 は stp
typedef struct { unsigned a, b; } R;
void v1(volatile R *r) { r->a = 1; r->b = 2; }
void v2(volatile unsigned *r, unsigned x) { r[0] = x; r[1] = x; r[1] = x; }
void v3(R *r, volatile unsigned *p) { r->a = 1; *p = 3; r->b = 2; }
void v4(volatile double *r, double x) { r[0] = x; r[1] = x; }
void v5(volatile R *r, R *q) { q->a = r->a; r->b = 2; r->a = 3; q->b = 4; }
void v6(unsigned *r, unsigned x) { *(volatile unsigned *)r = x; r[1] = x; }
void v7(volatile unsigned long *r, int n) { for (int i = 0; i < n; i++) { r[0] = i; r[1] = n; } }
void n1(R *r) { r->a = 1; r->b = 2; }
