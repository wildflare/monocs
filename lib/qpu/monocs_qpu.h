// GPU（VideoCore IV の QPU）で計算する（/usr/lib/qpu。-lqpu。2026-12-04）
//
// Zero 2 W のための関数で、Monocs の約束（ほかのハードウェアでもそのまま動く）の外。QPU はこの GPU にしかない。
// 同時に使えるのは 1 つのプログラムだけ。プログラムが終わると GPU の電源を切る。
//
// 使い方:
//   qpu_open();                                   // 電源を入れる（QPU の数 12 が返る）
//   QpuProgram *p = qpu_assemble(src);            // QPU のアセンブリを組み立てる（失敗は NULL と qpu_error()）
//   uint32_t *buf = qpu_alloc(4096);              // GPU から読み書きできるメモリ
//   uint32_t unif[2] = { qpu_bus(buf), 7 };       // ユニフォーム（QPU が unif で順に読む値）。番地は qpu_bus で
//   qpu_execute(p, 1, unif, 2, 1000);             // QPU 1 個で動かし、終わるまで待つ（時間の上限はミリ秒）
//   qpu_close();
//
// アセンブリの書き方（1 行に 1 つの命令。# か // から後は注釈。LABEL: でラベル）:
//   add r0, r1, r2 ; fmul ra1, r3, ra0           add の側と mul の側を ; で並べる（片方だけでもよい）
//   fadd.ifz.setf r0, r1, 2.0                     .ifz .ifnz .ifn .ifnn .ifc .ifnc で条件、.setf で印（Z・N・C）を更新
//   mov r0, unif                                  mov は add の側（or）、add が使われていれば mul の側（v8min）
//   ldi r1, 0x12345678   ldi r2, 1.5              32 ビットの値（整数か、小数点のある数は float）
//   nop ; thrend                                  信号: thrend ldtmu0 ldtmu1 tswitch lthrsw sbwait sbdone bkpt など
//   brr.anynz -, loop    brr ra0, done            分岐（相対）。後ろの 3 命令は必ず実行される。条件 .allz .anyz .allnz
//                                                 .anynz .alln .anyn .allnn .anynn .allc .anyc .allnc .anync（なしは常に）
//   sacq 0   srel 0                               セマフォ（0..15）を減らす・増やす
//   v8min r1, r0, r0 ; rot 3                      mul の側の結果を回す（要素 0 が要素 3 へ。1..15、rot r5 は r5 の要素 0
//                                                 の下の 4 ビット）。mul の入力は r0〜r3 だけ。小さな即値と一緒には使えない
//   add 側: fadd fsub fmin fmax fminabs fmaxabs ftoi itof add sub shr asr ror shl min max and or xor not clz v8adds v8subs
//   mul 側: fmul mul24 v8muld v8min v8max v8adds v8subs
//   読む: r0〜r5、ra0〜ra31、rb0〜rb31、unif、varying、elem_num（0..15）、qpu_num、vpm、vr_wait、vw_wait、mutex_acq、
//         小さな即値（整数 -16..15、float は 1.0 2.0 … 128.0 と 1/256 … 0.5。float の演算には 1.0 のように書く）
//   書く: r0〜r3、r5、ra0〜ra31、rb0〜rb31、vpm、vr_setup、vw_setup、vr_addr、vw_addr、host_int、mutex_rel、
//         sfu_recip sfu_recipsqrt sfu_exp sfu_log（結果は 2 命令後に r4）、tmu0_s など、nop（-）
//   1 つの命令で読める regfile は A から 1 つ・B から 1 つ。前の命令が書いた ra・rb はすぐ次では読めない（誤りにする）。
//   最後は "nop ; thrend" と、その後に 2 つの nop。資料: VideoCore IV 3D Architecture Reference Guide（Broadcom）
#pragma once

#include <stddef.h>
#include <stdint.h>

typedef struct QpuProgram QpuProgram;

int qpu_open(void);                 // QPU の数。-1 は使えない（errno: EBUSY = ほかが使っている）
void qpu_close(void);

QpuProgram *qpu_assemble(const char *src);
QpuProgram *qpu_assemble_file(const char *path);
const char *qpu_error(void);        // 最後の誤り（"line 3: ..."）
int qpu_program_length(const QpuProgram *p);   // 命令の数
void qpu_free_program(QpuProgram *p);

void *qpu_alloc(size_t size);       // GPU と共有するメモリ（4KB にそろう。0 で埋める）
void qpu_free(void *p);
uint32_t qpu_bus(const void *p);    // GPU から見た番地（ユニフォームに入れる）
uint32_t qpu_float(float f);        // float のビット（ユニフォームに入れる）

// nqpu 個（1..12）の QPU で p を動かし、全部が終わるまで待つ。uniforms は nqpu × nunif 個の値（q 番目の QPU は
// uniforms[q * nunif] から）。qpu_alloc のメモリは前後で ARM のキャッシュと合わせる。0、失敗は -1（ETIMEDOUT など）
int qpu_execute(QpuProgram *p, int nqpu, const uint32_t *uniforms, int nunif, int timeout_ms);

// アセンブラだけ（Linux でも動く）。命令の数、失敗は -1
int qpu_asm(const char *src, uint32_t **out, char *err, size_t errlen);
