// ssh の exec の標準入力を待っている間に、シグナルの関数が呼ばれ、その後で届いた入力も全部読めること（run.sh）。
// 出力: 呼ばれた回数（1 回以上か）、読んだバイト数、中身の FNV-1a
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <unistd.h>

static volatile sig_atomic_t fired;
static void on_alarm(int s) { (void)s; fired++; }

int main(void)
{
    static uint8_t buf[50000];
    signal(SIGALRM, on_alarm);      // SA_RESTART（読み込みは続く）
    alarm(1);
    ssize_t k = read(0, buf, 1);               // 入力は 2 秒後に来る
    int before = fired;
    uint32_t h = 2166136261u;
    long total = 0;
    while (k > 0) {
        for (ssize_t i = 0; i < k; i++)
            h = (h ^ buf[i]) * 16777619u;
        total += k;
        k = read(0, buf, 1 + (size_t)total % sizeof buf);    // いろいろな大きさで
    }
    printf("alarm %s, %ld bytes, %08x\n", before ? "while waiting" : "NOT delivered", total, (unsigned)h);
    return 0;
}
