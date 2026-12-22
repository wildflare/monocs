// always_inline をどこに書いても、ふつうの上限より大きい関数が展開される（呼び出しが残らない。2026-12-23。run.sh の 8m）
#define AI __attribute__((always_inline))
#define B {if(c>=5&&c<=9)return c-3;if(c>=15&&c<=19)return c-6;return c*7;}
AI static inline int p1(int c)B
static inline AI int p2(int c)B
static inline int AI p3(int c)B
static inline int p4(int c) AI;
static inline int p4(int c)B
[[gnu::always_inline]] static inline int p5(int c)B
static AI int p6(int c)B
int f1(int s){return p1(s);} int f2(int s){return p2(s);} int f3(int s){return p3(s);} int f4(int s){return p4(s);} int f5(int s){return p5(s);} int f6(int s){return p6(s);}
