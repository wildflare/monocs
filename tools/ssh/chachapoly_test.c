// chachapoly_test.py が使う。標準入力の 1 行ずつ（16 進）: 命令 鍵 通し番号 カウンタ データ → 結果
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../../services/sshd/chachapoly.h"
static int hex(const char *s, uint8_t *o) { int n = 0; for (; s[0] > ' ' && s[1]; s += 2) { unsigned v; sscanf(s, "%2x", &v); o[n++] = (uint8_t)v; } return n; }
static void show(const uint8_t *p, int n) { for (int i = 0; i < n; i++) printf("%02x", p[i]); }
int main(void)
{
    static char line[1 << 18], k[200], d[1 << 17];
    char op;
    unsigned seq;
    unsigned long long ctr;
    while (fgets(line, sizeof line, stdin)) {
        d[0] = 0;
        if (sscanf(line, "%c %199s %x %llx %131071s", &op, k, &seq, &ctr, d) < 4) return 1;
        uint8_t key[64], tag[16];
        hex(k, key);
        int n = (int)strlen(d) / 2;
        uint8_t *p = malloc((size_t)n + (op == 's' ? 16 : 0) + (n == 0 && op != 's'));       // ちょうどの大きさ（はみ出しを検査で見つける）
        hex(d, p);
        ChaPoly c;
        chapoly_init(&c, key);
        if (op == 'x') { chacha20_xor(c.body, seq, ctr, p, n); show(p, n); }
        else if (op == 'p') { poly1305(tag, key, p, n); show(tag, 16); }
        else if (op == 's') { chapoly_seal(&c, seq, p, n); show(p, n + 16); }
        else { uint32_t len = chapoly_length(&c, seq, p); bool ok = chapoly_open(&c, seq, p, n - 16); printf("%d %u ", ok, len); show(p, n - 16); }
        putchar('\n');
        free(p);
    }
}
