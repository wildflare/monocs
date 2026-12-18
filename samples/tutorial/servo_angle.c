// Chapter 5: moving a servo by angle (run -lpwm servo_angle.c [angle...])
// Wiring (SG90): brown → GND (pin 6), red → 5V (pin 2), orange → GPIO18 (pin 12)
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <monocs_pwm.h>

#define SERVO_PIN "GPIO18"   // a pin that can output PWM

// angle (0–180 degrees) → pulse width (an SG90 is about 500 µs at 0 and 2400 µs at 180; varies slightly per unit)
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
        nanosleep(&t, NULL);     // wait until it has moved
    }
    pwm_close(servo);            // stop the pulses (the servo goes limp)
    return 0;
}
