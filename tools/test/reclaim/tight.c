// サービスとして動き、残り LEFT MB までカーネル用のヒープを取ったままにする（tight.sh）
#include <stdlib.h>
#include <monocs_sysstat.h>
int service_start(int argc, char **argv)
{
    unsigned long left = strtoul(argv[1], 0, 0);
    static MonocsSysStat s;
    for (;;) {
        monocs_sysstat(&s);
        if ((s.mem_total - s.kernel_in_use - s.app_heap) >> 20 <= left)
            return 0;
        if (!malloc(1 << 20))
            return 1;
    }
}
int service_poll(void) { return 0; }
