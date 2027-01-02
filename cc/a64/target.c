// AArch64 の予定義マクロ（__aarch64__・__ARM_ARCH など）
#include "../pp_int.h"

void target_macros(void) {
  // AArch64（ARMv8.0-A）。値は Pi 5 の GCC 14（-mcpu=cortex-a53）の定義に合わせる。
  // 出典: Arm C Language Extensions（ACLE）6.4 節「Architecture and CPU names」ほか。
  // slimcc-a64 が対応していない機能を表すマクロ（__ARM_NEON、__ARM_FP16_* など）は定義しない。
  define_macro("__aarch64__", "1");
  define_macro("__AARCH64EL__", "1");
  define_macro("__AARCH64_CMODEL_SMALL__", "1");
  define_macro("__ARM_64BIT_STATE", "1");
  define_macro("__ARM_ARCH", "8");
  define_macro("__ARM_ARCH_8A", "1");
  define_macro("__ARM_ARCH_ISA_A64", "1");
  define_macro("__ARM_ARCH_PROFILE", "65");
  define_macro("__ARM_PCS_AAPCS64", "1");
  define_macro("__ARM_FP", "14");
  define_macro("__ARM_SIZEOF_MINIMAL_ENUM", "4");
  define_macro("__ARM_SIZEOF_WCHAR_T", "4");
  define_macro("__ARM_ALIGN_MAX_PWR", "28");
  define_macro("__ARM_ALIGN_MAX_STACK_PWR", "16");
}
