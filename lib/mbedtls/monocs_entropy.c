// mbedTLS の乱数の元（MBEDTLS_ENTROPY_HARDWARE_ALT。2026-12-13）: Monocs の getentropy（BCM2835 の RNG）
#include <unistd.h>
#include <stddef.h>
#include "mbedtls/build_info.h"
#include "mbedtls/entropy.h"
#include "entropy_poll.h"

int mbedtls_hardware_poll(void *data, unsigned char *output, size_t len, size_t *olen)
{
    (void)data;
    *olen = 0;
    while (len > 0) {
        size_t n = len > 256 ? 256 : len;   // getentropy は 1 回 256 バイトまで（POSIX）
        if (getentropy(output, n) != 0)
            return MBEDTLS_ERR_ENTROPY_SOURCE_FAILED;
        output += n;
        len -= n;
        *olen += n;
    }
    return 0;
}
