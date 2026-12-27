// 始まって 2 秒後に落ちるサービス（tools/test/fault/run.sh）
#include <time.h>
static time_t start;
int service_start(int argc, char **argv) { (void)argc; (void)argv; start = time(NULL); return 0; }
int service_poll(void)
{
    if (time(NULL) >= start + 2)
        *(volatile int *)32 = 1;
    return 0;
}
