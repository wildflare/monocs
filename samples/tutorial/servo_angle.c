// 5 章: サーボを角度で動かす（run -lpwm servo_angle.c [角度...]）
// つなぎ方（SG90）: 茶 → GND（6 番）、赤 → 5V（2 番）、橙 → GPIO18（12 番）
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <monocs_pwm.h>

#define SERVO_PIN "GPIO18"   // PWM を出せるピン

// 角度（0〜180 度）→ パルスの幅（SG90 はおよそ 500µs で 0 度、2400µs で 180 度。個体で少し違う）
static int pulse_of(int deg)
{
    return 500 + (2400 - 500) * deg / 180;
}

int main(int argc, char **argv)
{
    pwm_channel *servo = pwm_open(SERVO_PIN);
    if (!servo) {
        perror(SERVO_PIN);
        return 1;
    }
    int angles[] = {90, 0, 180, 90};
    int n = 4;
    for (int i = 0; i < (argc > 1 ? argc - 1 : n); i++) {
        int deg = argc > 1 ? atoi(argv[i + 1]) : angles[i];
        if (deg < 0 || deg > 180) {
            printf("%d: use 0 to 180\n", deg);
            continue;
        }
        printf("%3d degrees (%d us)\n", deg, pulse_of(deg));
        pwm_servo_us(servo, pulse_of(deg));
        struct timespec t = {1, 0};
        nanosleep(&t, NULL);     // 動き終わるまで待つ
    }
    pwm_close(servo);            // パルスを止める（サーボは力を抜く）
    return 0;
}
