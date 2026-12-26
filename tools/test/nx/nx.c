// データを機械語として実行できないこと、mmap・mprotect の PROT_EXEC なら実行できること（Linux と同じ）
//   nx MODE   動けば 42 を表示して 0、実行できなければ例外（139）
// 機械語・文字列リテラル・const を書き換えられないこと（w-…。例外 139）
// 変数のはみ出し・でたらめな番地が止まること（o-…。139）、大きな変数と malloc が使えること（u-…。0）
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>

static const unsigned code[] = {0x52800540, 0xd65f03c0};   // mov w0, #42; ret
static unsigned in_data[2] = {0x52800540, 0xd65f03c0};
static unsigned in_bss[2];
static _Thread_local unsigned in_tls[2];

static void call(void *p)
{
    __builtin___clear_cache((char *)p, (char *)p + sizeof code);
    int (*f)(void);
    memcpy(&f, &p, sizeof f);
    printf("%d\n", f());
}

static const char *const names[] = {"a", "b"};
static int nine(void) { return 9; }

// 機械語か定数に書いてみる
static int overwrite(const char *m)
{
    volatile char *p = NULL;
    int (*volatile f)(void) = nine;
    if (!strcmp(m, "w-code")) memcpy(&p, (void *)&f, sizeof p);
    if (!strcmp(m, "w-literal")) p = (char *)"literal";
    if (!strcmp(m, "w-const")) p = (char *)code;
    if (!strcmp(m, "w-names")) p = (char *)names;
    if (!strcmp(m, "w-data")) p = (char *)in_data;
    if (!p)
        return 4;
    *p = *p + 1;
    printf("written %d %s\n", f(), names[1]);
    return 0;
}

static char big[5 << 20];

static int bounds(const char *m)
{
    if (!strcmp(m, "o-after"))
        for (long i = 0; i < 64 << 20; i += 1024) (big + sizeof big)[i] = 1;
    if (!strcmp(m, "o-before"))
        for (long i = 1024; i < 64 << 20; i += 1024) (big - i)[0] = 1;
    // 書かずに読む（止まらなかったときに、OS のデータを壊さないように）
    if (!strcmp(m, "o-wild")) return *(volatile int *)0x30000000 & 0;
    if (!strcmp(m, "o-wild2")) return *(volatile int *)0x50000000 & 0;
    if (!strcmp(m, "o-hole")) return *(volatile int *)((char *)malloc(64) - (40 << 20)) & 0;    // ヒープの下
    if (!strcmp(m, "u-big")) {
        unsigned long s = 0;
        for (unsigned long i = 0; i < sizeof big; i++) big[i] = (char)i;
        for (unsigned long i = 0; i < sizeof big; i++) s += (unsigned char)big[i];
        printf("%lu\n", s);
        return 0;
    }
    if (!strcmp(m, "u-malloc")) {
        unsigned long s = 0;
        for (int k = 0; k < 40; k++) {      // 広げては返す
            unsigned long n = (unsigned long)(k % 6 + 1) << 23;
            unsigned char *p = malloc(n);
            if (!p) return 5;
            for (unsigned long i = 0; i < n; i += 4096) p[i] = (unsigned char)(i >> 12);
            for (unsigned long i = 0; i < n; i += 4096) s += p[i];
            free(p);
        }
        printf("%lu\n", s);
        return 0;
    }
    return 6;
}

static void *thread(void *p) { call(p); return NULL; }

int main(int argc, char **argv)
{
    const char *m = argc > 1 ? argv[1] : "";
    unsigned on_stack[2];
    void *p = NULL;
    setvbuf(stdout, NULL, _IONBF, 0);
    if (!strncmp(m, "w-", 2))
        return overwrite(m);
    if (m[0] && m[1] == '-')
        return bounds(m);
    if (!strcmp(m, "const")) p = (void *)code;
    if (!strcmp(m, "data")) p = in_data;
    if (!strcmp(m, "bss")) p = in_bss;
    if (!strcmp(m, "tls")) p = in_tls;
    if (!strcmp(m, "stack")) p = on_stack;
    if (!strcmp(m, "heap") || !strcmp(m, "thread")) p = malloc(64);
    if (!strcmp(m, "mmap")) p = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (!strcmp(m, "mmap-exec")) p = mmap(NULL, 4096, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (!strcmp(m, "mprotect")) p = mmap(NULL, 3 << 20, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (!p || p == MAP_FAILED)
        return 2;
    if (p != (void *)code)
        memcpy(p, code, sizeof code);
    if (!strcmp(m, "mprotect") && mprotect(p, 3 << 20, PROT_READ | PROT_EXEC))
        return 3;
    if (!strcmp(m, "thread")) {
        pthread_t t;
        pthread_create(&t, NULL, thread, p);
        pthread_join(t, NULL);
    } else {
        call(p);
    }
    return 0;
}
