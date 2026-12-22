// IPv4・IPv6 のアドレス 1 つ（2026-12-22）。ソケットの層（os/libc/socket.c・netdb.c。lwIP のヘッダーは htons などが
// ぶつかるので読めない）と、TCP・UDP・ICMP・DNS の API（os/net）の間で受け渡す形
#pragma once

#include <stdint.h>

typedef struct {
    uint8_t family;     // 0 = 決めていない（どこでも。IPv4）、4、6
    uint8_t b[16];      // ネットワークの順。IPv4 は頭の 4 バイト
    uint32_t scope;     // IPv6 のリンクローカルの口の番号（sin6_scope_id。if_nametoindex と同じ。0 = なし）
} net_addr;
