// ICMP の頭（Linux（glibc 2.41）と同じ形と値。picolibc にはない。2026-11-27、ping）。
// struct icmphdr（Linux の形）と、よく使う BSD の形 struct icmp の頭（icmp_type・icmp_id・icmp_seq など）
#ifndef _NETINET_IP_ICMP_H
#define _NETINET_IP_ICMP_H 1

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct icmphdr {
    uint8_t type;
    uint8_t code;
    uint16_t checksum;
    union {
        struct {
            uint16_t id;
            uint16_t sequence;
        } echo;
        uint32_t gateway;
        struct {
            uint16_t __glibc_reserved;
            uint16_t mtu;
        } frag;
    } un;
};

#define ICMP_ECHOREPLY      0
#define ICMP_DEST_UNREACH   3
#define ICMP_SOURCE_QUENCH  4
#define ICMP_REDIRECT       5
#define ICMP_ECHO           8
#define ICMP_TIME_EXCEEDED  11
#define ICMP_PARAMETERPROB  12
#define ICMP_TIMESTAMP      13
#define ICMP_TIMESTAMPREPLY 14
#define ICMP_INFO_REQUEST   15
#define ICMP_INFO_REPLY     16
#define ICMP_ADDRESS        17
#define ICMP_ADDRESSREPLY   18

// BSD の形（中身の部分は icmp_data だけ）
struct icmp {
    uint8_t icmp_type;
    uint8_t icmp_code;
    uint16_t icmp_cksum;
    union {
        struct {
            uint16_t icd_id;
            uint16_t icd_seq;
        } ih_idseq;
        uint32_t ih_void;
    } icmp_hun;
    union {
        uint8_t id_data[1];
    } icmp_dun;
};
#define icmp_id     icmp_hun.ih_idseq.icd_id
#define icmp_seq    icmp_hun.ih_idseq.icd_seq
#define icmp_data   icmp_dun.id_data

#define ICMP_MINLEN 8

#ifdef __cplusplus
}
#endif

#endif
