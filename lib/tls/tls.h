// tls.h: LibreSSL の libtls と同じ形の関数（2026-12-13。中身は BearSSL。libtls.c）。Linux・OpenBSD の libtls で
// 書いたプログラム（Gemini のブラウザ Telescope など）をソースのまま動かすため。-ltls（/usr/lib/tls）で使う。
//
// あるもの: クライアントだけ。tls_init、tls_config_new・free・error、tls_config_insecure_noverifycert・
//   noverifyname・noverifytime、tls_config_verify、tls_config_set_ca_file・ca_path、tls_config_set_keypair_mem・
//   keypair_file・cert_file・key_file・cert_mem・key_mem（クライアント証明書。RSA と EC の鍵、PEM）、
//   tls_config_set_protocols・parse_protocols（TLS 1.2 だけ。ほかの版は無視する）、tls_load_file・unload_file、
//   tls_client、tls_configure、tls_connect・connect_socket・connect_fds、tls_handshake、tls_read、tls_write、
//   tls_close、tls_free、tls_reset、tls_error、tls_peer_cert_provided、tls_peer_cert_hash（"SHA256:" と
//   相手の証明書の DER の SHA-256 の 16 進）、tls_conn_version・cipher・servername
// ないもの: サーバー（tls_server・tls_accept_*）、OCSP、セッションの再開、ALPN、TLS 1.3（BearSSL が対応しない）
//
// 待たない fd（O_NONBLOCK）なら、tls_handshake・read・write・close は TLS_WANT_POLLIN・TLS_WANT_POLLOUT を返す
// （libtls と同じ。同じ引数でもう一度呼ぶ）。相手の証明書は、既定では /etc/ssl/certs/ca-certificates.crt の
// 認証局と名前・期限で確かめる（monocs_tls.h と同じ）。
#ifndef HEADER_TLS_H
#define HEADER_TLS_H

#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>
#include <time.h>

#ifdef __cplusplus
extern "C" {
#endif

#define TLS_API 20200120

#define TLS_PROTOCOL_TLSv1_0 (1 << 1)
#define TLS_PROTOCOL_TLSv1_1 (1 << 2)
#define TLS_PROTOCOL_TLSv1_2 (1 << 3)
#define TLS_PROTOCOL_TLSv1_3 (1 << 4)
#define TLS_PROTOCOL_TLSv1 (TLS_PROTOCOL_TLSv1_0 | TLS_PROTOCOL_TLSv1_1 | TLS_PROTOCOL_TLSv1_2 | TLS_PROTOCOL_TLSv1_3)
#define TLS_PROTOCOLS_ALL TLS_PROTOCOL_TLSv1
#define TLS_PROTOCOLS_DEFAULT (TLS_PROTOCOL_TLSv1_2 | TLS_PROTOCOL_TLSv1_3)

#define TLS_WANT_POLLIN  -2
#define TLS_WANT_POLLOUT -3

struct tls;
struct tls_config;

int tls_init(void);

const char *tls_config_error(struct tls_config *config);
const char *tls_error(struct tls *ctx);

struct tls_config *tls_config_new(void);
void tls_config_free(struct tls_config *config);

int tls_config_set_ca_file(struct tls_config *config, const char *ca_file);
int tls_config_set_ca_path(struct tls_config *config, const char *ca_path);
int tls_config_set_cert_file(struct tls_config *config, const char *cert_file);
int tls_config_set_cert_mem(struct tls_config *config, const uint8_t *cert, size_t len);
int tls_config_set_key_file(struct tls_config *config, const char *key_file);
int tls_config_set_key_mem(struct tls_config *config, const uint8_t *key, size_t len);
int tls_config_set_keypair_file(struct tls_config *config, const char *cert_file, const char *key_file);
int tls_config_set_keypair_mem(struct tls_config *config, const uint8_t *cert, size_t cert_len, const uint8_t *key,
                               size_t key_len);
int tls_config_set_protocols(struct tls_config *config, uint32_t protocols);
int tls_config_parse_protocols(uint32_t *protocols, const char *protostr);

void tls_config_insecure_noverifycert(struct tls_config *config);
void tls_config_insecure_noverifyname(struct tls_config *config);
void tls_config_insecure_noverifytime(struct tls_config *config);
void tls_config_verify(struct tls_config *config);

struct tls *tls_client(void);
int tls_configure(struct tls *ctx, struct tls_config *config);
void tls_reset(struct tls *ctx);
void tls_free(struct tls *ctx);

int tls_connect(struct tls *ctx, const char *host, const char *port);
int tls_connect_fds(struct tls *ctx, int fd_read, int fd_write, const char *servername);
int tls_connect_servername(struct tls *ctx, const char *host, const char *port, const char *servername);
int tls_connect_socket(struct tls *ctx, int s, const char *servername);
int tls_handshake(struct tls *ctx);
ssize_t tls_read(struct tls *ctx, void *buf, size_t buflen);
ssize_t tls_write(struct tls *ctx, const void *buf, size_t buflen);
int tls_close(struct tls *ctx);

int tls_peer_cert_provided(struct tls *ctx);
const char *tls_peer_cert_hash(struct tls *ctx);
const char *tls_conn_version(struct tls *ctx);
const char *tls_conn_cipher(struct tls *ctx);
const char *tls_conn_servername(struct tls *ctx);

uint8_t *tls_load_file(const char *file, size_t *len, char *password);
void tls_unload_file(uint8_t *buf, size_t len);

#ifdef __cplusplus
}
#endif

#endif
