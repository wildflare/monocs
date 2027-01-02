// AArch64 のターゲットの記述のうち、前処理が使うもの（中間表現のものは ir_a64.h）
#pragma once

// AAPCS64 の va_list（Procedure Call Standard for the Arm 64-bit Architecture、
// 「Appendix: Variable argument lists」）。x86-64 と違い、配列ではなく構造体
#define TARGET_VA_LIST \
  "typedef struct __va_list {" \
  "  void *__stack;" \
  "  void *__gr_top;" \
  "  void *__vr_top;" \
  "  int __gr_offs;" \
  "  int __vr_offs;" \
  "} __builtin_va_list;"

// 名前のないビットフィールド（幅 0 を含む）の型も、構造体の境界に効くか。x86-64 SysV では効かない。Pi 5 の GCC 14 の動作に
// 合わせた（test-a64/layout.c で確認）。TODO: AAPCS64 の該当条項を確認して、ここに出典を書く
#define TARGET_UNNAMED_BITFIELD_ALIGN 1

void target_macros(void);     // __aarch64__ など（target.c）
