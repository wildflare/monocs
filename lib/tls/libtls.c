// LibreSSL の libtls と同じ形の関数（tls.h）を BearSSL の上に（2026-12-13）。Telescope（Gemini のブラウザ）を
// ソースのまま動かすため。関数の動き（戻り値・TLS_WANT_POLLIN/OUT・tls_peer_cert_hash の形）は OpenBSD の
// tls_init(3)・tls_read(3)・tls_conn_version(3)・tls_load_file(3) の説明による。
//
// - エンジン（br_ssl_engine）の 4 つの口を fd の read・write で回す。fd が待たない形なら、進めないところで
//   TLS_WANT_POLLIN・TLS_WANT_POLLOUT を返す（tls.c の monocs_tls_* は monocs_tcp_* と時間切れで回す別の道）
// - 相手の証明書: 確かめるときは br_x509_minimal（認証局は tls.c と同じ /etc/ssl/certs/ca-certificates.crt）。
//   noverifycert のときは確かめず、末端の証明書から公開鍵だけを取り出す（br_x509_decoder）。どちらでも末端の
//   証明書の DER の SHA-256 を取る（tls_peer_cert_hash。Gemini の TOFU）。これを 1 つの br_x509_class（Chain）で包む
// - クライアント証明書: PEM の証明書の鎖と鍵（RSA・EC。br_skey_decoder）で br_ssl_client_set_single_rsa・_ec
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <inc/bearssl.h>
#include "tls.h"

size_t monocs_tls_anchors(const br_x509_trust_anchor **out, const char **why);   // tls.c
void monocs_tls_set_ca_file(const char *path);  // tls.c

struct tls_config {
    bool noverifycert, noverifyname, noverifytime;
    char *ca_file;
    uint8_t *cert, *key;        // PEM（写し）
    size_t cert_len, key_len;
    char error[256];
};

// 相手の証明書の鎖を受ける x509 の口: 確かめる（mini）か、末端の公開鍵を取るだけか。末端の SHA-256 も取る
typedef struct {
    const br_x509_class *vtable;
    br_x509_minimal_context mini;
    bool verify;
    bool check_name;                // 確かめるとき、名前も照合するか（noverifyname でない）
    int depth;
    br_x509_decoder_context dec;    // 末端の証明書（確かめないときの公開鍵）
    br_sha256_context sha;
    unsigned char hash[32];
    bool have_hash;
} Chain;

struct tls {
    struct tls_config conf;
    int fd_read, fd_write;
    bool own_fd;                    // tls_connect が開いた fd（tls_close で閉じる）
    bool connected, handshaken, closing, eof;
    char *servername;
    br_ssl_client_context cc;
    Chain chain;
    unsigned char *iobuf;           // BR_SSL_BUFSIZE_BIDI
    br_x509_certificate *certs;     // クライアント証明書の鎖
    size_t ncerts;
    br_skey_decoder_context *skey;
    size_t write_pending;           // 受け取ったが、まだ送り切っていない tls_write の分
    char hash_text[8 + 64 + 1];
    char error[256];
};

// ---- エラー ----

static void set_error(char *buf, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, 256, fmt, ap);
    va_end(ap);
}

static const char *engine_error(int err)
{
    switch (err) {
    case BR_ERR_X509_EXPIRED: return "certificate has expired or is not yet valid";
    case BR_ERR_X509_NOT_TRUSTED: return "certificate verification failed: not signed by a trusted CA";
    case BR_ERR_X509_BAD_SERVER_NAME: return "name does not match the certificate";
    case BR_ERR_X509_TIME_UNKNOWN: return "the clock is not set";
    case BR_ERR_BAD_VERSION: return "the peer does not support TLS 1.2";
    case BR_ERR_NO_RANDOM: return "no random numbers";
    case BR_ERR_IO: return "I/O error";
    case BR_ERR_UNSUPPORTED_VERSION: return "unsupported protocol version";
    default: return nullptr;
    }
}

static int engine_fail(struct tls *t)
{
    int err = br_ssl_engine_last_error(&t->cc.eng);
    const char *s = engine_error(err);
    if (s)
        set_error(t->error, "%s", s);
    else if (err >= BR_ERR_SEND_FATAL_ALERT)
        set_error(t->error, "sent fatal alert %d", err - BR_ERR_SEND_FATAL_ALERT);
    else if (err >= BR_ERR_RECV_FATAL_ALERT)
        set_error(t->error, "received fatal alert %d", err - BR_ERR_RECV_FATAL_ALERT);
    else
        set_error(t->error, "TLS error %d", err);
    return -1;
}

const char *tls_error(struct tls *ctx)
{
    return ctx && ctx->error[0] ? ctx->error : nullptr;
}

const char *tls_config_error(struct tls_config *config)
{
    return config && config->error[0] ? config->error : nullptr;
}

int tls_init(void)
{
    return 0;
}

// ---- 設定 ----

struct tls_config *tls_config_new(void)
{
    return calloc(1, sizeof(struct tls_config));
}

static void conf_clear(struct tls_config *c)
{
    free(c->ca_file);
    if (c->key)
        memset(c->key, 0, c->key_len);
    free(c->key);
    free(c->cert);
    memset(c, 0, sizeof *c);
}

void tls_config_free(struct tls_config *config)
{
    if (!config)
        return;
    conf_clear(config);
    free(config);
}

static int set_mem(struct tls_config *c, uint8_t **dst, size_t *dlen, const uint8_t *src, size_t len)
{
    uint8_t *p = malloc(len + 1);
    if (!p) {
        set_error(c->error, "out of memory");
        return -1;
    }
    memcpy(p, src, len);
    p[len] = 0;
    if (*dst && dst == &c->key)
        memset(*dst, 0, *dlen);
    free(*dst);
    *dst = p;
    *dlen = len;
    return 0;
}

int tls_config_set_cert_mem(struct tls_config *config, const uint8_t *cert, size_t len)
{
    return set_mem(config, &config->cert, &config->cert_len, cert, len);
}

int tls_config_set_key_mem(struct tls_config *config, const uint8_t *key, size_t len)
{
    return set_mem(config, &config->key, &config->key_len, key, len);
}

int tls_config_set_keypair_mem(struct tls_config *config, const uint8_t *cert, size_t cert_len, const uint8_t *key,
                               size_t key_len)
{
    if (tls_config_set_cert_mem(config, cert, cert_len) == -1)
        return -1;
    return tls_config_set_key_mem(config, key, key_len);
}

static int set_file(struct tls_config *c, bool key, const char *file)
{
    size_t len;
    uint8_t *p = tls_load_file(file, &len, nullptr);
    if (!p) {
        set_error(c->error, "failed to read %s: %s", file, strerror(errno));
        return -1;
    }
    int r = key ? tls_config_set_key_mem(c, p, len) : tls_config_set_cert_mem(c, p, len);
    tls_unload_file(p, len);
    return r;
}

int tls_config_set_cert_file(struct tls_config *config, const char *cert_file)
{
    return set_file(config, false, cert_file);
}

int tls_config_set_key_file(struct tls_config *config, const char *key_file)
{
    return set_file(config, true, key_file);
}

int tls_config_set_keypair_file(struct tls_config *config, const char *cert_file, const char *key_file)
{
    if (set_file(config, false, cert_file) == -1)
        return -1;
    return set_file(config, true, key_file);
}

int tls_config_set_ca_file(struct tls_config *config, const char *ca_file)
{
    char *p = strdup(ca_file);
    if (!p) {
        set_error(config->error, "out of memory");
        return -1;
    }
    free(config->ca_file);
    config->ca_file = p;
    return 0;
}

int tls_config_set_ca_path(struct tls_config *config, const char *ca_path)
{
    (void)ca_path;      // フォルダの認証局（ハッシュの名前のファイル）は読まない: いつもの 1 つのファイルを使う
    set_error(config->error, "CA directories are not supported");
    return -1;
}

int tls_config_set_protocols(struct tls_config *config, uint32_t protocols)
{
    if (!(protocols & TLS_PROTOCOL_TLSv1_2)) {      // BearSSL のクライアントは TLS 1.0〜1.2。ここでは 1.2 だけ
        set_error(config->error, "only TLS 1.2 is supported");
        return -1;
    }
    return 0;
}

int tls_config_parse_protocols(uint32_t *protocols, const char *protostr)
{
    // libtls と同じ書き方: "secure"・"default"・"all"・"legacy"・"tlsv1.2" などを ',' か ':' で区切り、前に ! で外す
    uint32_t p = 0;
    char *s = strdup(protostr ? protostr : "default"), *save = nullptr;
    if (!s)
        return -1;
    for (char *w = strtok_r(s, ",:", &save); w; w = strtok_r(nullptr, ",:", &save)) {
        bool neg = *w == '!' || *w == '-';
        if (neg)
            w++;
        uint32_t v;
        if (!strcasecmp(w, "all") || !strcasecmp(w, "legacy"))
            v = TLS_PROTOCOLS_ALL;
        else if (!strcasecmp(w, "default") || !strcasecmp(w, "secure"))
            v = TLS_PROTOCOLS_DEFAULT;
        else if (!strcasecmp(w, "tlsv1"))
            v = TLS_PROTOCOL_TLSv1;
        else if (!strcasecmp(w, "tlsv1.0"))
            v = TLS_PROTOCOL_TLSv1_0;
        else if (!strcasecmp(w, "tlsv1.1"))
            v = TLS_PROTOCOL_TLSv1_1;
        else if (!strcasecmp(w, "tlsv1.2"))
            v = TLS_PROTOCOL_TLSv1_2;
        else if (!strcasecmp(w, "tlsv1.3"))
            v = TLS_PROTOCOL_TLSv1_3;
        else {
            free(s);
            return -1;
        }
        p = neg ? p & ~v : p | v;
    }
    free(s);
    *protocols = p;
    return 0;
}

void tls_config_insecure_noverifycert(struct tls_config *config)
{
    config->noverifycert = true;
}

void tls_config_insecure_noverifyname(struct tls_config *config)
{
    config->noverifyname = true;
}

void tls_config_insecure_noverifytime(struct tls_config *config)
{
    config->noverifytime = true;
}

void tls_config_verify(struct tls_config *config)
{
    config->noverifycert = config->noverifyname = config->noverifytime = false;
}

uint8_t *tls_load_file(const char *file, size_t *len, char *password)
{
    if (password) {     // 暗号化した鍵は読めない
        errno = ENOTSUP;
        return nullptr;
    }
    int fd = open(file, O_RDONLY);
    if (fd < 0)
        return nullptr;
    struct stat st;
    if (fstat(fd, &st) == -1 || st.st_size < 0) {
        close(fd);
        return nullptr;
    }
    size_t n = (size_t)st.st_size, got = 0;
    uint8_t *p = malloc(n + 1);
    if (!p) {
        close(fd);
        errno = ENOMEM;
        return nullptr;
    }
    while (got < n) {
        ssize_t r = read(fd, p + got, n - got);
        if (r <= 0) {
            int e = r < 0 ? errno : EIO;
            close(fd);
            free(p);
            errno = e;
            return nullptr;
        }
        got += (size_t)r;
    }
    close(fd);
    p[n] = 0;
    *len = n;
    return p;
}

void tls_unload_file(uint8_t *buf, size_t len)
{
    if (buf)
        memset(buf, 0, len);
    free(buf);
}

// ---- 相手の証明書の鎖（Chain） ----

static void chain_start_chain(const br_x509_class **ctx, const char *server_name)
{
    Chain *c = (Chain *)ctx;
    c->depth = 0;
    c->have_hash = false;
    if (c->verify)
        c->mini.vtable->start_chain(&c->mini.vtable, c->check_name ? server_name : nullptr);
}

static void chain_start_cert(const br_x509_class **ctx, uint32_t length)
{
    Chain *c = (Chain *)ctx;
    if (c->depth == 0) {
        br_x509_decoder_init(&c->dec, nullptr, nullptr);
        br_sha256_init(&c->sha);
    }
    if (c->verify)
        c->mini.vtable->start_cert(&c->mini.vtable, length);
}

static void chain_append(const br_x509_class **ctx, const unsigned char *buf, size_t len)
{
    Chain *c = (Chain *)ctx;
    if (c->depth == 0) {
        br_x509_decoder_push(&c->dec, buf, len);
        br_sha256_update(&c->sha, buf, len);
    }
    if (c->verify)
        c->mini.vtable->append(&c->mini.vtable, buf, len);
}

static void chain_end_cert(const br_x509_class **ctx)
{
    Chain *c = (Chain *)ctx;
    if (c->depth == 0) {
        br_sha256_out(&c->sha, c->hash);
        c->have_hash = true;
    }
    c->depth++;
    if (c->verify)
        c->mini.vtable->end_cert(&c->mini.vtable);
}

static unsigned chain_end_chain(const br_x509_class **ctx)
{
    Chain *c = (Chain *)ctx;
    if (c->verify)
        return c->mini.vtable->end_chain(&c->mini.vtable);
    if (c->depth == 0)
        return BR_ERR_X509_EMPTY_CHAIN;
    int err = br_x509_decoder_last_error(&c->dec);
    return err ? (unsigned)err : 0;
}

static const br_x509_pkey *chain_get_pkey(const br_x509_class *const *ctx, unsigned *usages)
{
    Chain *c = (Chain *)ctx;
    if (c->verify)
        return c->mini.vtable->get_pkey(&c->mini.vtable, usages);
    if (usages)
        *usages = BR_KEYTYPE_KEYX | BR_KEYTYPE_SIGN;
    return br_x509_decoder_get_pkey(&c->dec);
}

static const br_x509_class chain_vtable = {
    sizeof(Chain), chain_start_chain, chain_start_cert, chain_append, chain_end_cert, chain_end_chain, chain_get_pkey,
};

// 期限を見ない（noverifytime）
static int any_time(void *tctx, uint32_t nbd, uint32_t nbs, uint32_t nad, uint32_t nas)
{
    (void)tctx, (void)nbd, (void)nbs, (void)nad, (void)nas;
    return 0;
}

// ---- クライアント証明書（PEM） ----

typedef struct {
    unsigned char *p;
    size_t len, cap;
    bool failed;
} Bytes;

static void bytes_append(void *ctx, const void *src, size_t len)
{
    Bytes *b = ctx;
    if (b->failed)
        return;
    if (b->len + len > b->cap) {
        size_t cap = b->cap ? b->cap * 2 : 2048;
        while (cap < b->len + len)
            cap *= 2;
        unsigned char *q = realloc(b->p, cap);
        if (!q) {
            b->failed = true;
            return;
        }
        b->p = q;
        b->cap = cap;
    }
    memcpy(b->p + b->len, src, len);
    b->len += len;
}

// PEM の中の物を順に DER にして fn に渡す（名前と中身）。だめなら false
static bool pem_each(const uint8_t *pem, size_t len, bool (*fn)(void *, const char *, Bytes *), void *arg)
{
    br_pem_decoder_context pc;
    br_pem_decoder_init(&pc);
    Bytes der = {0};
    char name[128] = "";
    bool in = false, ok = true;
    while (len > 0 && ok) {
        size_t k = br_pem_decoder_push(&pc, pem, len);
        pem += k;
        len -= k;
        switch (br_pem_decoder_event(&pc)) {
        case BR_PEM_BEGIN_OBJ:
            snprintf(name, sizeof name, "%s", br_pem_decoder_name(&pc));
            der.len = 0;
            der.failed = false;
            in = true;
            br_pem_decoder_setdest(&pc, bytes_append, &der);
            break;
        case BR_PEM_END_OBJ:
            if (in)
                ok = !der.failed && fn(arg, name, &der);
            in = false;
            break;
        case BR_PEM_ERROR:
            ok = false;
            break;
        }
    }
    if (der.p)
        memset(der.p, 0, der.cap);
    free(der.p);
    return ok && !in;
}

static bool add_cert(void *arg, const char *name, Bytes *der)
{
    struct tls *t = arg;
    if (strcmp(name, "CERTIFICATE") && strcmp(name, "X509 CERTIFICATE"))
        return true;
    br_x509_certificate *c = realloc(t->certs, (t->ncerts + 1) * sizeof *c);
    if (!c)
        return false;
    t->certs = c;
    unsigned char *d = malloc(der->len);
    if (!d)
        return false;
    memcpy(d, der->p, der->len);
    t->certs[t->ncerts++] = (br_x509_certificate){d, der->len};
    return true;
}

static bool add_key(void *arg, const char *name, Bytes *der)
{
    struct tls *t = arg;
    if (strcmp(name, "RSA PRIVATE KEY") && strcmp(name, "EC PRIVATE KEY") && strcmp(name, "PRIVATE KEY"))
        return true;
    if (t->skey)
        return true;        // 最初の鍵だけ
    t->skey = malloc(sizeof *t->skey);
    if (!t->skey)
        return false;
    br_skey_decoder_init(t->skey);
    br_skey_decoder_push(t->skey, der->p, der->len);
    return br_skey_decoder_last_error(t->skey) == 0 && br_skey_decoder_key_type(t->skey) != 0;
}

static void free_keypair(struct tls *t)
{
    for (size_t i = 0; i < t->ncerts; i++)
        free(t->certs[i].data);
    free(t->certs);
    t->certs = nullptr;
    t->ncerts = 0;
    if (t->skey)
        memset(t->skey, 0, sizeof *t->skey);
    free(t->skey);
    t->skey = nullptr;
}

static int load_keypair(struct tls *t)
{
    free_keypair(t);
    if (!t->conf.cert && !t->conf.key)
        return 0;
    if (!t->conf.cert || !t->conf.key) {
        set_error(t->error, "both a certificate and a key are needed");
        return -1;
    }
    if (!pem_each(t->conf.cert, t->conf.cert_len, add_cert, t) || t->ncerts == 0) {
        set_error(t->error, "failed to load certificate");
        free_keypair(t);
        return -1;
    }
    if (!pem_each(t->conf.key, t->conf.key_len, add_key, t) || !t->skey) {
        set_error(t->error, "failed to load private key");
        free_keypair(t);
        return -1;
    }
    return 0;
}

// ---- つなぐ ----

struct tls *tls_client(void)
{
    struct tls *t = calloc(1, sizeof *t);
    if (!t)
        return nullptr;
    t->fd_read = t->fd_write = -1;
    return t;
}

int tls_configure(struct tls *ctx, struct tls_config *config)
{
    struct tls_config *c = &ctx->conf;
    conf_clear(c);
    c->noverifycert = config->noverifycert;
    c->noverifyname = config->noverifyname;
    c->noverifytime = config->noverifytime;
    if ((config->ca_file && !(c->ca_file = strdup(config->ca_file))) ||
        (config->cert && set_mem(c, &c->cert, &c->cert_len, config->cert, config->cert_len) == -1) ||
        (config->key && set_mem(c, &c->key, &c->key_len, config->key, config->key_len) == -1)) {
        set_error(ctx->error, "out of memory");
        return -1;
    }
    return load_keypair(ctx);
}

static void conn_clear(struct tls *t)
{
    if (t->own_fd) {
        if (t->fd_read >= 0)
            close(t->fd_read);
        if (t->fd_write >= 0 && t->fd_write != t->fd_read)
            close(t->fd_write);
    }
    t->fd_read = t->fd_write = -1;
    t->own_fd = t->connected = t->handshaken = t->closing = t->eof = false;
    free(t->servername);
    t->servername = nullptr;
    if (t->iobuf)
        memset(t->iobuf, 0, BR_SSL_BUFSIZE_BIDI);
    free(t->iobuf);
    t->iobuf = nullptr;
    t->write_pending = 0;
    t->hash_text[0] = 0;
}

void tls_reset(struct tls *ctx)
{
    if (!ctx)
        return;
    conn_clear(ctx);
    free_keypair(ctx);
    conf_clear(&ctx->conf);
    ctx->error[0] = 0;
}

void tls_free(struct tls *ctx)
{
    if (!ctx)
        return;
    tls_reset(ctx);
    free(ctx);
}

// 名前が IP アドレスか（libtls と同じく SNI を送らない）
static bool is_address(const char *s)
{
    unsigned char a[16];
    return inet_pton(AF_INET, s, a) == 1 || inet_pton(AF_INET6, s, a) == 1;
}

int tls_connect_fds(struct tls *ctx, int fd_read, int fd_write, const char *servername)
{
    struct tls *t = ctx;
    if (t->connected) {
        set_error(t->error, "already connected");
        return -1;
    }
    t->error[0] = 0;
    bool verify = !t->conf.noverifycert;
    const br_x509_trust_anchor *ta = nullptr;
    size_t nta = 0;
    if (verify) {
        const char *why;
        monocs_tls_set_ca_file(ctx->conf.ca_file);      // tls_config_set_ca_file のもの（なければ既定）
        nta = monocs_tls_anchors(&ta, &why);
        if (!nta) {
            set_error(t->error, "%s", why && *why ? why : "no CA certificates");
            return -1;
        }
    }
    unsigned char seed[32];
    if (getentropy(seed, sizeof seed) != 0) {
        set_error(t->error, "no random numbers (getentropy failed)");
        return -1;
    }
    if (!(t->iobuf = malloc(BR_SSL_BUFSIZE_BIDI))) {
        set_error(t->error, "out of memory");
        return -1;
    }
    if (servername && !(t->servername = strdup(servername))) {
        set_error(t->error, "out of memory");
        return -1;
    }
    t->fd_read = fd_read;
    t->fd_write = fd_write;
    br_ssl_client_init_full(&t->cc, &t->chain.mini, ta, nta);
    Chain *c = &t->chain;
    c->vtable = &chain_vtable;
    c->verify = verify;
    c->check_name = !t->conf.noverifyname;
    if (verify) {
        if (t->conf.noverifytime) {
            br_x509_minimal_set_time_callback(&c->mini, nullptr, any_time);
        } else {
            // 日時: 0 年 1 月 1 日からの日数（1970-01-01 は 719528）と、その日の秒（bearssl_x509.h）
            time_t now = time(nullptr);
            br_x509_minimal_set_time(&c->mini, (uint32_t)(now / 86400) + 719528, (uint32_t)(now % 86400));
        }
    }
    br_ssl_engine_set_x509(&t->cc.eng, &c->vtable);
    br_ssl_engine_set_versions(&t->cc.eng, BR_TLS12, BR_TLS12);
    if (t->skey) {
        if (br_skey_decoder_key_type(t->skey) == BR_KEYTYPE_RSA) {
            br_ssl_client_set_single_rsa(&t->cc, t->certs, t->ncerts, br_skey_decoder_get_rsa(t->skey),
                                         br_rsa_pkcs1_sign_get_default());
        } else {
            br_x509_decoder_context d;
            br_x509_decoder_init(&d, nullptr, nullptr);
            br_x509_decoder_push(&d, t->certs[0].data, t->certs[0].data_len);
            br_ssl_client_set_single_ec(&t->cc, t->certs, t->ncerts, br_skey_decoder_get_ec(t->skey),
                                        BR_KEYTYPE_KEYX | BR_KEYTYPE_SIGN, br_x509_decoder_get_signer_key_type(&d),
                                        br_ec_get_default(), br_ecdsa_sign_asn1_get_default());
        }
    }
    br_ssl_engine_set_buffer(&t->cc.eng, t->iobuf, BR_SSL_BUFSIZE_BIDI, 1);
    br_ssl_engine_inject_entropy(&t->cc.eng, seed, sizeof seed);
    memset(seed, 0, sizeof seed);
    // 名前: SNI と、確かめるときの照合に使う。IP アドレスなら SNI を送らない（照合もしない）
    // （noverifyname なら、SNI は送り、照合だけしない: chain_start_chain）
    const char *name = servername && !is_address(servername) ? servername : nullptr;
    if (!br_ssl_client_reset(&t->cc, name, 0))
        return engine_fail(t);
    t->connected = true;
    return 0;
}

int tls_connect_socket(struct tls *ctx, int s, const char *servername)
{
    return tls_connect_fds(ctx, s, s, servername);
}

int tls_connect_servername(struct tls *ctx, const char *host, const char *port, const char *servername)
{
    struct addrinfo hints = {0}, *res;
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    int e = getaddrinfo(host, port, &hints, &res);
    if (e) {
        set_error(ctx->error, "%s: %s", host, gai_strerror(e));
        return -1;
    }
    int s = -1;
    for (struct addrinfo *a = res; a; a = a->ai_next) {
        s = socket(a->ai_family, a->ai_socktype, a->ai_protocol);
        if (s < 0)
            continue;
        if (connect(s, a->ai_addr, a->ai_addrlen) == 0)
            break;
        close(s);
        s = -1;
    }
    freeaddrinfo(res);
    if (s < 0) {
        set_error(ctx->error, "connect: %s", strerror(errno));
        return -1;
    }
    if (tls_connect_socket(ctx, s, servername ? servername : host) == -1) {
        close(s);
        return -1;
    }
    ctx->own_fd = true;
    return 0;
}

int tls_connect(struct tls *ctx, const char *host, const char *port)
{
    // libtls と同じく、host が "名前:ポート" なら port を省ける
    char h[256];
    const char *colon = strrchr(host, ':');
    if (!port && colon && (size_t)(colon - host) < sizeof h) {
        memcpy(h, host, (size_t)(colon - host));
        h[colon - host] = 0;
        return tls_connect_servername(ctx, h, colon + 1, h);
    }
    if (!port) {
        set_error(ctx->error, "no port provided");
        return -1;
    }
    return tls_connect_servername(ctx, host, port, host);
}

// ---- エンジンを回す ----

static ssize_t fd_write(int fd, const void *p, size_t n)
{
    ssize_t w = send(fd, p, n, MSG_NOSIGNAL);
    if (w < 0 && errno == ENOTSOCK)
        w = write(fd, p, n);
    return w;
}

// たまっている送るレコードを書き切る。0 = 書いた、TLS_WANT_POLLOUT、-1 = エラー
static int flush_records(struct tls *t)
{
    for (;;) {
        unsigned st = br_ssl_engine_current_state(&t->cc.eng);
        if (!(st & BR_SSL_SENDREC))
            return 0;
        size_t len;
        unsigned char *p = br_ssl_engine_sendrec_buf(&t->cc.eng, &len);
        ssize_t n = fd_write(t->fd_write, p, len);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK)
                return TLS_WANT_POLLOUT;
            set_error(t->error, "write: %s", strerror(errno));
            return -1;
        }
        br_ssl_engine_sendrec_ack(&t->cc.eng, (size_t)n);
    }
}

// want（BR_SSL_SENDAPP・BR_SSL_RECVAPP の組）のどれかが開くまで回す。0 = 開いた、1 = 閉じた（相手が閉じた、
// close_notify なしも）、TLS_WANT_POLLIN・TLS_WANT_POLLOUT、-1 = エラー
static int pump(struct tls *t, unsigned want)
{
    for (int spins = 0;; spins++) {
        unsigned st = br_ssl_engine_current_state(&t->cc.eng);
        if (st & BR_SSL_CLOSED) {
            if (br_ssl_engine_last_error(&t->cc.eng) != BR_ERR_OK)
                return engine_fail(t);
            return 1;
        }
        if (st & BR_SSL_SENDREC) {      // 送るものが先（相手はこれを待っている）
            int r = flush_records(t);
            if (r)
                return r;
            continue;
        }
        if (st & want)
            return 0;
        if (st & BR_SSL_RECVREC) {
            if (t->eof)
                return 1;
            size_t len;
            unsigned char *p = br_ssl_engine_recvrec_buf(&t->cc.eng, &len);
            ssize_t n = read(t->fd_read, p, len);
            if (n < 0) {
                if (errno == EINTR)
                    continue;
                if (errno == EAGAIN || errno == EWOULDBLOCK)
                    return TLS_WANT_POLLIN;
                set_error(t->error, "read: %s", strerror(errno));
                return -1;
            }
            if (n == 0) {
                t->eof = true;
                return 1;
            }
            br_ssl_engine_recvrec_ack(&t->cc.eng, (size_t)n);
            continue;
        }
        if (spins > 2) {        // どの口も開かない（送りたいのに受けたデータが読まれていない、など）
            set_error(t->error, "TLS engine stalled");
            return -1;
        }
        br_ssl_engine_flush(&t->cc.eng, 0);
    }
}

int tls_handshake(struct tls *ctx)
{
    struct tls *t = ctx;
    if (!t->connected) {
        set_error(t->error, "not connected");
        return -1;
    }
    if (t->handshaken)
        return 0;
    int r = pump(t, BR_SSL_SENDAPP | BR_SSL_RECVAPP);   // ハンドシェイクが済むと、送る口が開く
    if (r == 1) {
        if (!t->error[0])
            set_error(t->error, "handshake failed: connection closed");
        return -1;
    }
    if (r)
        return r;
    t->handshaken = true;
    return 0;
}

ssize_t tls_read(struct tls *ctx, void *buf, size_t buflen)
{
    struct tls *t = ctx;
    if (!t->handshaken) {
        int r = tls_handshake(t);
        if (r)
            return r;
    }
    for (;;) {
        unsigned st = br_ssl_engine_current_state(&t->cc.eng);
        if (st & BR_SSL_RECVAPP) {
            if (buflen == 0)
                return 0;
            size_t n;
            unsigned char *p = br_ssl_engine_recvapp_buf(&t->cc.eng, &n);
            if (n > buflen)
                n = buflen;
            memcpy(buf, p, n);
            br_ssl_engine_recvapp_ack(&t->cc.eng, n);
            return (ssize_t)n;
        }
        int r = pump(t, BR_SSL_RECVAPP);
        if (r == 1)
            return 0;           // 終わり（close_notify なしも。Gemini のサーバーは送らないことが多い）
        if (r)
            return r;
    }
}

ssize_t tls_write(struct tls *ctx, const void *buf, size_t buflen)
{
    struct tls *t = ctx;
    if (!t->handshaken) {
        int r = tls_handshake(t);
        if (r)
            return r;
    }
    if (t->write_pending) {     // 前の呼び出しで受け取った分を送り切ったら、その長さを返す（libtls と同じく同じ引数で呼び直す）
        int r = flush_records(t);
        if (r)
            return r;
        size_t n = t->write_pending;
        t->write_pending = 0;
        return (ssize_t)n;
    }
    if (buflen == 0)
        return 0;
    int r = pump(t, BR_SSL_SENDAPP);
    if (r == 1) {
        set_error(t->error, "connection closed");
        return -1;
    }
    if (r)
        return r;
    size_t n;
    unsigned char *p = br_ssl_engine_sendapp_buf(&t->cc.eng, &n);
    if (n > buflen)
        n = buflen;
    memcpy(p, buf, n);
    br_ssl_engine_sendapp_ack(&t->cc.eng, n);
    br_ssl_engine_flush(&t->cc.eng, 0);
    r = flush_records(t);
    if (r == TLS_WANT_POLLOUT) {
        t->write_pending = n;
        return r;
    }
    if (r)
        return r;
    return (ssize_t)n;
}

int tls_close(struct tls *ctx)
{
    struct tls *t = ctx;
    int r = 0;
    if (t->connected && !t->eof) {
        // close_notify を送る（相手の返事は待たない）
        if (!t->closing) {
            br_ssl_engine_close(&t->cc.eng);
            t->closing = true;
        }
        r = flush_records(t);
        if (r == TLS_WANT_POLLOUT)
            return r;
    }
    if (t->own_fd) {
        if (t->fd_read >= 0)
            close(t->fd_read);
        if (t->fd_write >= 0 && t->fd_write != t->fd_read)
            close(t->fd_write);
        t->fd_read = t->fd_write = -1;
        t->own_fd = false;
    }
    t->eof = true;
    return r < 0 ? -1 : 0;
}

// ---- 相手と接続のこと ----

int tls_peer_cert_provided(struct tls *ctx)
{
    return ctx->chain.have_hash;
}

const char *tls_peer_cert_hash(struct tls *ctx)
{
    if (!ctx->chain.have_hash) {
        set_error(ctx->error, "no peer certificate");
        return nullptr;
    }
    static const char hex[] = "0123456789abcdef";
    char *p = ctx->hash_text;
    memcpy(p, "SHA256:", 7);
    p += 7;
    for (int i = 0; i < 32; i++) {
        *p++ = hex[ctx->chain.hash[i] >> 4];
        *p++ = hex[ctx->chain.hash[i] & 15];
    }
    *p = 0;
    return ctx->hash_text;
}

const char *tls_conn_version(struct tls *ctx)
{
    if (!ctx->handshaken)
        return nullptr;
    switch (br_ssl_engine_get_version(&ctx->cc.eng)) {
    case BR_TLS10: return "TLSv1";
    case BR_TLS11: return "TLSv1.1";
    case BR_TLS12: return "TLSv1.2";
    default: return "unknown";
    }
}

const char *tls_conn_cipher(struct tls *ctx)
{
    if (!ctx->handshaken)
        return nullptr;
    switch (ctx->cc.eng.session.cipher_suite) {
    case BR_TLS_ECDHE_ECDSA_WITH_AES_128_GCM_SHA256: return "ECDHE-ECDSA-AES128-GCM-SHA256";
    case BR_TLS_ECDHE_ECDSA_WITH_AES_256_GCM_SHA384: return "ECDHE-ECDSA-AES256-GCM-SHA384";
    case BR_TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256: return "ECDHE-RSA-AES128-GCM-SHA256";
    case BR_TLS_ECDHE_RSA_WITH_AES_256_GCM_SHA384: return "ECDHE-RSA-AES256-GCM-SHA384";
    case BR_TLS_ECDHE_ECDSA_WITH_CHACHA20_POLY1305_SHA256: return "ECDHE-ECDSA-CHACHA20-POLY1305";
    case BR_TLS_ECDHE_RSA_WITH_CHACHA20_POLY1305_SHA256: return "ECDHE-RSA-CHACHA20-POLY1305";
    default: return "unknown";
    }
}

const char *tls_conn_servername(struct tls *ctx)
{
    return ctx->servername;
}
