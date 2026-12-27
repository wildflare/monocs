// /usr/lib/mbedtls の設定のまま、MicroPython の側だけデバッグの表示を切る（modtls_mbedtls.c は、MBEDTLS_DEBUG_C があると
// 通信の中身をいつも画面に出す）
#include "mbedtls/mbedtls_config.h"
#undef MBEDTLS_DEBUG_C
