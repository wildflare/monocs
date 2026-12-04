// SD カードのセクタを直接読んで出す（電源断の調べ用。tools/test/power/analyze.py）。Monocs で動かす
//   secdump hex START COUNT   セクタごとに「sector 16 進の 1024 文字」の行
//   secdump hash FILE         FILE の行（セクタの番号か「A-B」）のセクタごとに「sector FNV-1a」の行
// 番号はカードの頭からの絶対のセクタ（monocs_disk_read。書き出していない分は先に書き出される）
#include <monocs.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint8_t buf[256 * 512];

static uint32_t fnv(const uint8_t *p, size_t n)
{
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < n; i++)
        h = (h ^ p[i]) * 16777619u;
    return h;
}

static int hashes(uint32_t a, uint32_t b)
{
    while (a <= b) {
        uint32_t n = b - a + 1 < 256 ? b - a + 1 : 256;
        if (monocs_disk_read(a, n, buf) != 0) {
            fprintf(stderr, "secdump: cannot read sector %u\n", (unsigned)a);
            return 1;
        }
        for (uint32_t i = 0; i < n; i++)
            printf("%u %08x\n", (unsigned)(a + i), (unsigned)fnv(buf + i * 512, 512));
        a += n;
    }
    return 0;
}

int main(int argc, char **argv)
{
    if (argc == 4 && !strcmp(argv[1], "hex")) {
        uint32_t s = (uint32_t)strtoul(argv[2], nullptr, 0), n = (uint32_t)strtoul(argv[3], nullptr, 0);
        for (uint32_t i = 0; i < n; i++) {
            if (monocs_disk_read(s + i, 1, buf) != 0) {
                fprintf(stderr, "secdump: cannot read sector %u\n", (unsigned)(s + i));
                return 1;
            }
            printf("%u ", (unsigned)(s + i));
            for (int k = 0; k < 512; k++)
                printf("%02x", buf[k]);
            printf("\n");
        }
        return 0;
    }
    if (argc == 3 && !strcmp(argv[1], "hash")) {
        FILE *f = fopen(argv[2], "r");
        if (!f) {
            perror(argv[2]);
            return 1;
        }
        char line[64];
        int bad = 0;
        while (fgets(line, sizeof line, f)) {
            unsigned a, b;
            int k = sscanf(line, "%u-%u", &a, &b);
            if (k == 1)
                b = a;
            if (k >= 1)
                bad |= hashes(a, b);
        }
        fclose(f);
        return bad;
    }
    fprintf(stderr, "usage: secdump hex START COUNT | secdump hash FILE\n");
    return 2;
}
