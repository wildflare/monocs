// ping のソケットの中身（ICMP の echo。os/net/icmp_api.c。ソケットの層 os/libc/socket.c から使う）
#pragma once
#include "net_addr.h"

int icmp_api_open(bool v6);                  // ハンドル（0 以上）か -1
int icmp_api_bind(int h, int id);           // 識別子（0 なら空いている番号）。0 で成功、-1 = 使われている
int icmp_api_id(int h);                     // 今の識別子（まだなら 0）
int icmp_api_sendto(int h, const net_addr *a, const void *buf, int len, int ttl);  // -1 = 送れない、-2 = 中身が違う
int icmp_api_recv(int h, void *buf, int len, net_addr *from, int *ttl);   // 待たない。-1 = まだない、-2 = ハンドルが違う
int icmp_api_ready(int h, bool *readable);
void icmp_api_close(int h);
