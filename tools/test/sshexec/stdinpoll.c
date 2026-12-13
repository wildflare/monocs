// ssh の exec（ssh HOST 'コマンド'）の標準入力を poll・select で待つ（tools/test/sshexec/run.sh）。
// 届いていない間は読めないと答え、届いたら読め、終わり（EOF）も読めると答えること（Linux のパイプと同じ）
#include <poll.h>
#include <stdio.h>
#include <sys/select.h>
#include <unistd.h>

int main(void)
{
    struct pollfd p = {0, POLLIN, 0};
    int n = poll(&p, 1, 0);
    printf("before: poll=%d\n", n);
    fd_set r;
    FD_ZERO(&r);
    FD_SET(0, &r);
    struct timeval tv = {0, 0};
    printf("before: select=%d\n", select(1, &r, NULL, NULL, &tv));
    fflush(stdout);
    int total = 0;
    for (;;) {
        n = poll(&p, 1, 5000);
        if (n <= 0) {
            printf("poll timed out\n");
            return 1;
        }
        char buf[64];
        ssize_t k = read(0, buf, sizeof buf);
        if (k <= 0)
            break;
        total += (int)k;
    }
    printf("read %d bytes, then EOF\n", total);
    return 0;
}
