/*
 * Monocs の mbedTLS の設定（2026-12-13）。/usr/lib/mbedtls/mbedtls/mbedtls_config.h に入る。
 * mbedTLS 3.6 の元の設定（third_party/mbedtls の include/mbedtls/mbedtls_config.h。tools/tls/mklib.sh が
 * mbedtls_config_default.h の名前で写す）を読み、Monocs に合わせて変える。ライブラリとアプリが同じヘッダーを
 * 読むので、構造体の形も同じになる。
 */
#include "mbedtls/mbedtls_config_default.h"

/* 乱数: Monocs には /dev/urandom がないので、getentropy（BCM2835 の RNG）から取る（monocs_entropy.c） */
#define MBEDTLS_NO_PLATFORM_ENTROPY
#define MBEDTLS_ENTROPY_HARDWARE_ALT

/* Arm の暗号の命令（AES・SHA）は使わない: Zero 2 W の Cortex-A53（BCM2837）にはなく、slimcc は arm_neon.h の
   組み込み関数にも対応していない */
#undef MBEDTLS_AESCE_C

/* スレッド: Monocs の pthread。PSA の暗号の状態をスレッドの間で守る */
#define MBEDTLS_THREADING_C
#define MBEDTLS_THREADING_PTHREAD
