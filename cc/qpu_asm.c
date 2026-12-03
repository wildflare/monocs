// QPU（VideoCore IV の GPU）のアセンブラを、コンパイラの部品として取り込む（2026-12-04）。
// #pragma omp target のループを QPU の機械語にするとき、cc/omp_qpu.inc が qpu_asm を呼ぶ。
// 本体は /usr/lib/qpu と共有（lib/qpu/qpu_asm.c。ハードウェアに触らない C。書き換える静的な変数はない）。
#include "../lib/qpu/qpu_asm.c"
