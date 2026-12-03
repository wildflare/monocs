// QPU のアセンブラ（lib/qpu/qpu_asm.c）を Linux で試す（tools/qpu/test.sh）
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "monocs_qpu.h"

int main(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr, "usage: asmtest FILE.qasm\n");
        return 2;
    }
    FILE *f = fopen(argv[1], "r");
    if (!f) {
        perror(argv[1]);
        return 2;
    }
    static char src[1 << 20];
    size_t n = fread(src, 1, sizeof src - 1, f);
    fclose(f);
    src[n] = '\0';
    uint32_t *w;
    char err[200];
    int k = qpu_asm(src, &w, err, sizeof err);
    if (k < 0) {
        printf("error: %s\n", err);
        return 1;
    }
    for (int i = 0; i < k; i++)
        printf("%08x %08x\n", w[i * 2], w[i * 2 + 1]);
    free(w);
    return 0;
}
