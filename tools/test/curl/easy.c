// libcurl（-lcurl）の easy の関数を使う小さなアプリ（2026-12-13。tools/test/curl/run.sh）。
// URL を取ってきて、受け取ったバイト数・応答の番号・Content-Type を出す。Linux でも同じ出力
#include <curl/curl.h>
#include <stdio.h>
#include <string.h>

static size_t on_data(char *p, size_t size, size_t n, void *user)
{
    size_t *total = user;
    *total += size * n;
    (void)p;
    return size * n;
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr, "usage: easy URL\n");
        return 2;
    }
    curl_global_init(CURL_GLOBAL_DEFAULT);
    CURL *h = curl_easy_init();
    size_t total = 0;
    curl_easy_setopt(h, CURLOPT_URL, argv[1]);
    curl_easy_setopt(h, CURLOPT_WRITEFUNCTION, on_data);
    curl_easy_setopt(h, CURLOPT_WRITEDATA, &total);
    CURLcode rc = curl_easy_perform(h);
    long code = 0;
    char *ct = NULL;
    curl_easy_getinfo(h, CURLINFO_RESPONSE_CODE, &code);
    curl_easy_getinfo(h, CURLINFO_CONTENT_TYPE, &ct);
    printf("rc=%d (%s) code=%ld bytes=%zu type=%s\n", (int)rc, curl_easy_strerror(rc), code, total, ct ? ct : "-");
    CURLU *u = curl_url();
    char *host = NULL;
    if (curl_url_set(u, CURLUPART_URL, argv[1], 0) == CURLUE_OK && curl_url_get(u, CURLUPART_HOST, &host, 0) == CURLUE_OK)
        printf("host=%s\n", host);
    curl_free(host);
    curl_url_cleanup(u);
    curl_easy_cleanup(h);
    curl_global_cleanup();
    return rc == CURLE_OK ? 0 : 1;
}
