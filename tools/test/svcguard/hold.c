// VFS のロックを 7 秒持つ（tools/test/svcguard.sh。サービスがロックを待つ間は、見張りが数えないこと）
#include <monocs.h>
#include <stdio.h>
#include <time.h>

int main(void)
{
    monocs_fs_repair_begin();
    struct timespec a, b;
    clock_gettime(CLOCK_MONOTONIC, &a);
    do
        clock_gettime(CLOCK_MONOTONIC, &b);
    while (b.tv_sec - a.tv_sec < 7);
    monocs_fs_repair_end();
    printf("hold done\n");
    return 0;
}
