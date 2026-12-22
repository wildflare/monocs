// ICMPv6 の頭（Linux（glibc 2.41）と同じ形）。ping のソケット（socket(AF_INET6, SOCK_DGRAM, IPPROTO_ICMPV6)）で使う
#ifndef _NETINET_ICMP6_H
#define _NETINET_ICMP6_H 1

#include <stdint.h>
#include "in.h"

struct icmp6_hdr {
    uint8_t icmp6_type;
    uint8_t icmp6_code;
    uint16_t icmp6_cksum;       // 送るときは OS が入れる
    union {
        uint32_t icmp6_un_data32[1];
        uint16_t icmp6_un_data16[2];
        uint8_t icmp6_un_data8[4];
    } icmp6_dataun;
};
#define icmp6_data32    icmp6_dataun.icmp6_un_data32
#define icmp6_data16    icmp6_dataun.icmp6_un_data16
#define icmp6_data8     icmp6_dataun.icmp6_un_data8
#define icmp6_pptr      icmp6_data32[0]
#define icmp6_mtu       icmp6_data32[0]
#define icmp6_id        icmp6_data16[0]
#define icmp6_seq       icmp6_data16[1]

#define ICMP6_DST_UNREACH       1
#define ICMP6_PACKET_TOO_BIG    2
#define ICMP6_TIME_EXCEEDED     3
#define ICMP6_PARAM_PROB        4
#define ICMP6_INFOMSG_MASK      0x80
#define ICMP6_ECHO_REQUEST      128
#define ICMP6_ECHO_REPLY        129

#endif
