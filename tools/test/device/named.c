// 名前で選ぶ GPIO・I2C・PWM の関数（gpio_open など）を、何もつないでいない実機で確かめる（compat_dev.sh の 8）
// GPIO5・6・18 を使う。I2C のバス 1 の 0x76 には何もつないでいないこと（BME280 をつないだら 0x77 などに変える）
#include <stdio.h>
#include <errno.h>
#include <string.h>
#include <monocs_gpio.h>
#include <monocs_i2c.h>
#include <monocs_pwm.h>

static int fails;
#define CHECK(c, ...) do { if (c) printf("ok   "); else { printf("NG   "); fails++; } printf(__VA_ARGS__); printf("\n"); } while (0)

int main(void)
{
    int n = 0;
    for (const char *s; (s = gpio_line_name(n)); n++)
        ;
    CHECK(n == 26 && !strcmp(gpio_line_name(0), "GPIO0") && !strcmp(gpio_line_name(25), "GPIO27"), "gpio names %d", n);
    gpio_line *o = gpio_open("GPIO5", GPIO_OUTPUT);
    CHECK(o && gpio_get(o) == 0, "output starts low");
    CHECK(gpio_set(o, 1) == 0 && gpio_get(o) == 1, "set high");
    gpio_close(o);
    CHECK(gpio_get_mode(5) == GPIO_IN, "close -> input");
    gpio_line *u = gpio_open("gpio6", GPIO_INPUT | GPIO_PULL_UP);
    CHECK(u && gpio_get(u) == 1, "pull up reads 1");
    gpio_close(u);
    u = gpio_open("GPIO6", GPIO_INPUT | GPIO_PULL_DOWN);
    CHECK(u && gpio_get(u) == 0, "pull down reads 0");
    CHECK(gpio_wait(u, GPIO_EDGE_RISING, 50) == 0, "wait times out");
    gpio_close(u);
    errno = 0;
    CHECK(!gpio_open("GPIO14", GPIO_OUTPUT) && errno == EBUSY, "GPIO14 busy");
    errno = 0;
    CHECK(!gpio_open("GPIO28", GPIO_OUTPUT) && errno == ENOENT, "GPIO28 no");
    CHECK(!gpio_open("LED", GPIO_OUTPUT) && errno == ENOENT, "LED no");
    errno = 0;
    CHECK(!gpio_open("GPIO5", GPIO_OUTPUT | GPIO_PULL_UP) && errno == EINVAL, "output with pull");
    CHECK(!gpio_open("GPIO05", GPIO_INPUT), "GPIO05 no");

    CHECK(!strcmp(i2c_bus_name(0), "i2c-1") && i2c_bus_name(2) == NULL, "i2c names");
    i2c_device *d = i2c_device_open(NULL, 0x76, 100000);
    errno = 0;
    CHECK(d && i2c_device_read_reg(d, 0xD0) == -1 && errno == ENXIO, "no device -> ENXIO");
    i2c_device_close(d);
    CHECK(i2c_bus_probe("i2c-1", 0x76) == 0, "probe 0x76 -> 0");
    errno = 0;
    CHECK(!i2c_device_open("i2c-7", 0x76, 0) && errno == ENOENT, "i2c-7 no");

    pwm_channel *c = pwm_open("GPIO18");
    double f, duty;
    CHECK(c && pwm_set_period(c, 1000000, 250000) == 0 && pwm_get(18, &f, &duty) == 1 && f > 999 && f < 1001 &&
              duty > 0.249 && duty < 0.251, "pwm 1kHz 25%% (%g %g)", f, duty);
    CHECK(pwm_servo_us(c, 1500) == 0 && pwm_get(18, &f, &duty) == 1 && f > 49.9 && f < 50.1, "servo 50Hz");
    pwm_close(c);
    CHECK(pwm_get(18, &f, &duty) == 0 && gpio_get_mode(18) == GPIO_OUT && gpio_read(18) == 0, "pwm closed");
    errno = 0;
    CHECK(!pwm_open("GPIO5") && errno == ENOENT, "pwm GPIO5 no");
    printf("%d failed\n", fails);
    return fails != 0;
}
