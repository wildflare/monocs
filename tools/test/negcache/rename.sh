# フォルダの名前を変えた後に、古いヘッダー・「ない」という覚えを使わないこと（run.sh から。V= は 1 1 2 2 1 3 3 4 3 4）
cd /root/test
for d in d1 d2 e e/inc2 z; do mkdir $d; done
echo '#define V 1' > d1/h.h; echo '#define V 2' > d2/h.h; echo '#define V 3' > e/inc2/h.h; echo '#define V 4' > z/h.h
P='#include <stdio.h>
#include "h.h"
int main(void) { printf("V=%d\n", V); }'
echo "$P" > d1/p.c; echo "$P" > d2/p.c; echo "$P" > e/p.c
run d1/p.c; run d1/p.c; run d2/p.c
mv d1 dx; mv d2 d1; run d1/p.c; run dx/p.c
run -Ie/inc1 -Ie/inc2 e/p.c; run -Ie/inc1 -Ie/inc2 e/p.c
mv z e/inc1; run -Ie/inc1 -Ie/inc2 e/p.c
mv e/inc1 z; run -Ie/inc1 -Ie/inc2 e/p.c
mv z/h.h e/inc2/h.h; run -Ie/inc1 -Ie/inc2 e/p.c
