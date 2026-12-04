// 数えるだけのサービス（tools/test/svcguard.sh）。止めたときに数を出す
#include <stdio.h>
static unsigned long count;
int service_poll(void)
{
    count++;
    return 0;
}
void service_stop(void)
{
    printf("ok polled %s\n", count > 100000 ? "many times" : "too few times");
}
