// services/sshd/ed25519.c の試験の本体（tools/ssh/ed25519_test.py が行を流す）。
// 1 行に「公開鍵 署名 メッセージ」の 16 進、答えは 1（正しい）か 0
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../../services/sshd/ed25519.h"

static size_t unhex(const char *s, unsigned char *out)
{
    size_t n = 0;
    for (; s[0] && s[1] && s[0] != ' ' && s[0] != '\n'; s += 2)
        sscanf(s, "%2hhx", &out[n++]);
    return n;
}

int main(void)
{
    static char line[70000];
    static unsigned char pub[64], sig[128], msg[40000];
    while (fgets(line, sizeof line, stdin)) {
        char *a = strtok(line, " \n"), *b = strtok(NULL, " \n"), *c = strtok(NULL, " \n");
        if (!a || !b)
            continue;
        size_t pn = unhex(a, pub), sn = unhex(b, sig), mn = c && strcmp(c, "-") ? unhex(c, msg) : 0;
        printf("%d\n", pn == 32 && sn == 64 && ed25519_verify(pub, sig, msg, mn));
    }
    return 0;
}
