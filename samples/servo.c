// サーボモーター（SG90 など）を動かす。ハードウェアの PWM（/usr/lib/pwm）で、50Hz のパルスを出す。
//   cc -o servo -lpwm /usr/share/samples/servo.c && ./servo                  GPIO18 で、真ん中 → 端から端へゆっくり → 真ん中、で止める
//   cc -o servo -lpwm /usr/share/samples/servo.c && ./servo PIN US           PIN に US マイクロ秒のパルスを出し続ける（シェルの pwm 18 servo US と同じ）
//   cc -o servo -lpwm /usr/share/samples/servo.c && ./servo PIN MIN MAX      端を MIN・MAX マイクロ秒にして動かす（既定 1000・2000）
// つなぎ方（SG90）: 茶 = GND（ヘッダーの 6 番など）、赤 = 5V（2・4 番。止まると Pi が落ちるときは別の 5V から、GND を共通に）、
//   橙 = 信号（GPIO18 = 12 番）。PIN は PWM を出せるピンの名前（Zero 2 W では GPIO12・GPIO13・GPIO18・GPIO19）
// パルスの幅と角度: SG90 はおよそ 1000µs で一方の端、1500µs で真ん中、2000µs で反対の端（個体で違う。500〜2400µs まで
// 動くものも多いが、端に当たって唸るときは戻す）
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <monocs_pwm.h>

static void sleep_ms(int ms)
{
    struct timespec t = {ms / 1000, (long)(ms % 1000) * 1000000};
    nanosleep(&t, NULL);
}

static void move(pwm_channel *c, int from, int to, int step_us, int wait_ms)
{
    int dir = to > from ? 1 : -1;
    for (int us = from; dir > 0 ? us <= to : us >= to; us += dir * step_us) {
        pwm_servo_us(c, us);
        sleep_ms(wait_ms);
    }
    pwm_servo_us(c, to);
}

int main(int argc, char **argv)
{
    const char *pin = argc > 1 ? argv[1] : "GPIO18";
    pwm_channel *c = pwm_open(pin);
    if (!c) {
        perror(pin);
        return 1;
    }
    if (argc == 3) {
        int us = atoi(argv[2]);
        if (pwm_servo_us(c, us) < 0) {
            perror("servo");
            return 1;
        }
        printf("%s: %d us（出し続ける。止めるのはシェルの pwm コマンドの off）\n", pin, us);
        return 0;      // 閉じない（波は出たまま）
    }
    int lo = argc > 3 ? atoi(argv[2]) : 1000, hi = argc > 3 ? atoi(argv[3]) : 2000;
    if (lo < 400 || hi > 2600 || lo >= hi) {
        fprintf(stderr, "usage: servo [PIN [US | MIN MAX]]  (US 400-2600)\n");
        return 1;
    }
    pwm_servo_us(c, 1500);
    printf("%s: center (1500 us)\n", pin);
    sleep_ms(1000);
    printf("-> %d us\n", lo);
    move(c, 1500, lo, 10, 15);
    sleep_ms(500);
    printf("-> %d us\n", hi);
    move(c, lo, hi, 10, 15);
    sleep_ms(500);
    printf("-> center\n");
    move(c, hi, 1500, 10, 15);
    sleep_ms(500);
    pwm_close(c);       // パルスを止める（サーボは力を抜く）
    printf("done（パルスを止めた）\n");
    return 0;
}
