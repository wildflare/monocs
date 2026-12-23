// libevent（/usr/lib/event）の試験（2026-12-04）。Linux（gcc -levent）と Monocs（run -levent）で同じ出力になること。
//   evtest           バッファ・ユーティリティ・時間と pipe のイベント・bufferevent の組・URI
//   evtest http PORT N   HTTP のサーバー（evhttp）。N 回答えたら終わる（tools/test/event/run.sh が curl で叩く）
#include <event2/buffer.h>
#include <event2/bufferevent.h>
#include <event2/event.h>
#include <event2/http.h>
#include <event2/keyvalq_struct.h>
#include <event2/util.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void t_buffer(void)
{
    struct evbuffer *b = evbuffer_new();
    evbuffer_add(b, "hello ", 6);
    evbuffer_add_printf(b, "world %d %s\r\nsecond line\nthird", 42, "x");
    printf("buffer len %zu\n", evbuffer_get_length(b));
    struct evbuffer_ptr p = evbuffer_search(b, "world", 5, NULL);
    printf("search world at %ld\n", (long)p.pos);
    size_t n;
    char *l1 = evbuffer_readln(b, &n, EVBUFFER_EOL_CRLF);
    char *l2 = evbuffer_readln(b, &n, EVBUFFER_EOL_LF);
    char *l3 = evbuffer_readln(b, &n, EVBUFFER_EOL_LF);
    printf("lines [%s] [%s] %s left %zu\n", l1, l2, l3 ? l3 : "(null)", evbuffer_get_length(b));
    free(l1);
    free(l2);
    free(l3);
    struct evbuffer *c = evbuffer_new();
    for (int i = 0; i < 1000; i++)
        evbuffer_add_printf(c, "%04d,", i);
    evbuffer_add_buffer(b, c);
    evbuffer_drain(b, 100);
    char head[16] = {0};
    evbuffer_copyout(b, head, 15);
    printf("big len %zu head %s\n", evbuffer_get_length(b), head);
    unsigned char *flat = evbuffer_pullup(b, -1);
    unsigned sum = 0;
    for (size_t i = 0; i < evbuffer_get_length(b); i++)
        sum = sum * 31 + flat[i];
    printf("pullup sum %08x\n", sum);
    evbuffer_free(b);
    evbuffer_free(c);
}

static void t_util(void)
{
    struct in_addr a;
    char s[64];
    printf("pton %d ", evutil_inet_pton(AF_INET, "192.168.10.20", &a));
    printf("ntop %s\n", evutil_inet_ntop(AF_INET, &a, s, sizeof s));
    struct sockaddr_storage ss;
    int len = sizeof ss;
    int r = evutil_parse_sockaddr_port("10.0.0.1:8080", (struct sockaddr *)&ss, &len);
    struct sockaddr_in *sin = (struct sockaddr_in *)&ss;
    printf("parse %d port %d\n", r, ntohs(sin->sin_port));
    evutil_snprintf(s, 8, "%s", "truncated text");
    printf("snprintf [%s] strtoll %lld ascii_strcasecmp %d\n", s, (long long)evutil_strtoll("-123456789012", NULL, 10),
           evutil_ascii_strcasecmp("Hello", "hELLO"));
    unsigned char rnd[32] = {0};
    evutil_secure_rng_get_bytes(rnd, sizeof rnd);
    int nz = 0;
    for (int i = 0; i < 32; i++)
        nz += rnd[i] != 0;
    printf("rng nonzero %d\n", nz > 20);
}

static struct event_base *base;
static int order[8], norder;

static void on_timer(evutil_socket_t fd, short what, void *arg)
{
    (void)fd;
    (void)what;
    order[norder++] = (int)(long)arg;
}

static void on_pipe(evutil_socket_t fd, short what, void *arg)
{
    char buf[32];
    int n = (int)read(fd, buf, sizeof buf - 1);
    buf[n > 0 ? n : 0] = '\0';
    printf("pipe event %s%s read [%s]\n", what & EV_READ ? "READ" : "", what & EV_TIMEOUT ? "TIMEOUT" : "", buf);
    event_del((struct event *)arg);
}

static void on_active(evutil_socket_t fd, short what, void *arg)
{
    (void)fd;
    printf("active event res %d arg %s\n", what, (const char *)arg);
}

static void t_events(void)
{
    base = event_base_new();
    struct event *t[3];
    int ms[3] = {30, 10, 20};
    for (int i = 0; i < 3; i++) {
        t[i] = evtimer_new(base, on_timer, (void *)(long)(i + 1));
        struct timeval tv = {0, ms[i] * 1000};
        evtimer_add(t[i], &tv);
    }
    int fds[2];
    if (pipe(fds) != 0) {
        perror("pipe");
        return;
    }
    struct event *pe = event_new(base, fds[0], EV_READ | EV_PERSIST, on_pipe, NULL);
    event_assign(pe, base, fds[0], EV_READ | EV_PERSIST, on_pipe, pe);
    event_add(pe, NULL);
    struct event *ae = event_new(base, -1, 0, on_active, "hello");
    event_active(ae, EV_WRITE, 0);
    write(fds[1], "ping", 4);
    struct timeval t0, t1;
    evutil_gettimeofday(&t0, NULL);
    event_base_dispatch(base);
    evutil_gettimeofday(&t1, NULL);
    long el = (t1.tv_sec - t0.tv_sec) * 1000 + (t1.tv_usec - t0.tv_usec) / 1000;
    printf("timers fired in order %d %d %d, loop took 30-200 ms: %d\n", order[0], order[1], order[2], el >= 29 && el < 200);
    for (int i = 0; i < 3; i++)
        event_free(t[i]);
    event_free(pe);
    event_free(ae);
    close(fds[0]);
    close(fds[1]);
    event_base_free(base);
}

static void pair_read(struct bufferevent *bev, void *arg)
{
    (void)arg;
    char buf[64];
    size_t n = bufferevent_read(bev, buf, sizeof buf - 1);
    buf[n] = '\0';
    printf("pair got [%s]\n", buf);
    if (!strcmp(buf, "ping"))
        bufferevent_write(bev, "pong", 4);
}

static void t_pair(void)
{
    base = event_base_new();
    struct bufferevent *pair[2];
    bufferevent_pair_new(base, BEV_OPT_CLOSE_ON_FREE, pair);
    bufferevent_setcb(pair[0], pair_read, NULL, NULL, NULL);
    bufferevent_setcb(pair[1], pair_read, NULL, NULL, NULL);
    bufferevent_enable(pair[0], EV_READ);
    bufferevent_enable(pair[1], EV_READ);
    bufferevent_write(pair[0], "ping", 4);
    event_base_dispatch(base);
    bufferevent_free(pair[0]);
    bufferevent_free(pair[1]);
    event_base_free(base);
}

static void t_uri(void)
{
    struct evhttp_uri *u = evhttp_uri_parse("http://user@example.com:8080/a/b%20c?x=1&y=two#frag");
    printf("uri %s %s %s %d %s %s %s\n", evhttp_uri_get_scheme(u), evhttp_uri_get_userinfo(u), evhttp_uri_get_host(u),
           evhttp_uri_get_port(u), evhttp_uri_get_path(u), evhttp_uri_get_query(u), evhttp_uri_get_fragment(u));
    struct evkeyvalq q;
    evhttp_parse_query_str(evhttp_uri_get_query(u), &q);
    printf("query y=%s x=%s z=%s\n", evhttp_find_header(&q, "y"), evhttp_find_header(&q, "x"),
           evhttp_find_header(&q, "z") ? "?" : "(none)");
    evhttp_clear_headers(&q);
    evhttp_uri_free(u);
    char *e = evhttp_encode_uri("a b/c&d=é");
    char *d = evhttp_decode_uri(e);
    char *h = evhttp_htmlescape("<a href=\"x\">&'</a>");
    printf("encode %s decode %s html %s\n", e, d, h);
    free(e);
    free(d);
    free(h);
}

static int http_left;
static struct event_base *hbase;

static void on_request(struct evhttp_request *req, void *arg)
{
    (void)arg;
    struct evbuffer *b = evbuffer_new();
    struct evkeyvalq q;
    evhttp_parse_query(evhttp_request_get_uri(req), &q);
    const char *cmd = evhttp_find_header(&q, "cmd");
    evhttp_add_header(evhttp_request_get_output_headers(req), "Content-Type", "text/plain");
    struct evbuffer *in = evhttp_request_get_input_buffer(req);
    evbuffer_add_printf(b, "%s %s cmd=%s body=%zu\n",
                        evhttp_request_get_command(req) == EVHTTP_REQ_POST ? "POST" : "GET",
                        evhttp_uri_get_path(evhttp_request_get_evhttp_uri(req)), cmd ? cmd : "-",
                        evbuffer_get_length(in));
    int up = cmd && !strcmp(cmd, "up");
    if (cmd && !strcmp(cmd, "big"))
        for (int i = 0; i < 20000; i++)
            evbuffer_add_printf(b, "line %05d\n", i);
    evhttp_clear_headers(&q);
    if (cmd && !strcmp(cmd, "missing"))
        evhttp_send_error(req, HTTP_NOTFOUND, NULL);
    else
        evhttp_send_reply(req, HTTP_OK, "OK", b);
    evbuffer_free(b);
    // 起動を待つ確認（/up）は数えない（時間切れでやり直すと数がずれて、最後の答えを待たずに終わっていた。2026-12-23）
    if (!up && --http_left == 0)
        event_base_loopexit(hbase, &(struct timeval){0, 200000});
}

int main(int argc, char **argv)
{
    if (argc == 4 && !strcmp(argv[1], "http")) {
        hbase = event_base_new();
        struct evhttp *h = evhttp_new(hbase);
        http_left = atoi(argv[3]);
        if (evhttp_bind_socket(h, "0.0.0.0", (unsigned short)atoi(argv[2])) != 0) {
            printf("bind failed\n");
            return 1;
        }
        evhttp_set_gencb(h, on_request, NULL);
        printf("listening\n");
        fflush(stdout);
        event_base_dispatch(hbase);
        evhttp_free(h);
        event_base_free(hbase);
        printf("served\n");
        return 0;
    }
    t_buffer();
    t_util();
    t_events();
    t_pair();
    t_uri();
    return 0;
}
