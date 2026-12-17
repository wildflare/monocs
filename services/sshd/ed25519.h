// Ed25519 の署名の確かめ（RFC 8032。services/sshd/ed25519.c）
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// pub（32 バイト）の鍵で、msg に対する sig（64 バイト）が正しいか
bool ed25519_verify(const uint8_t pub[32], const uint8_t sig[64], const uint8_t *msg, size_t len);
