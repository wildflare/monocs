// IPv6 のアドレスの文字列との変換（os/libc/inet6.c）
#pragma once
#include <stdint.h>

bool inet6_parse(const char *s, uint8_t out[16]);       // "%口" は付けない
void inet6_format(const uint8_t a[16], char out[46]);
