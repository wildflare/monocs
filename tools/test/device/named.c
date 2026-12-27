// 名前で選ぶ GPIO・I2C・PWM・SPI・softuart の関数（gpio_open など）を、何もつないでいない実機で確かめる（compat_dev.sh の 8）
// GPIO5・6・18 を使う。I2C のバス 1 の 0x76 には何もつないでいないこと（BME280 をつないだら 0x77 などに変える）
#include <stdint.h>
#include <stdio.h>
#include <errno.h>
#include <string.h>
#include <unistd.h>
#include <monocs_gpio.h>
#include <monocs_i2c.h>
#include <monocs_pwm.h>
#include <monocs_spi.h>
#include <monocs_softuart.h>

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
    CHECK(gpio_watch(u, GPIO_EDGE_RISING) == 0 && gpio_watched(u) == 0, "watch: nothing yet");
    gpio_pull(6, GPIO_PULL_UP);
    usleep(100);
    int first = gpio_watched(u), again = gpio_watched(u);
    CHECK(first == 1 && again == 0, "watch: rising once (%d %d)", first, again);
    CHECK(gpio_watch(u, 0) == 0, "watch off");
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

    // SPI（2026-12-18）: 何もつないでいないので、開く・閉じる・名前・速さだけ
    CHECK(!strcmp(spi_device_name(0), "spi0.0") && !strcmp(spi_device_name(1), "spi0.1") && spi_device_name(2) == NULL,
          "spi names");
    spi_device *sd = spi_device_open(NULL, 1000000, SPI_MODE_0);
    int hz = spi_device_get_hz(sd);
    CHECK(sd && hz > 900000 && hz <= 1000000, "spi0.0 open (%d Hz)", hz);
    uint8_t tx[2] = {0xA5, 0x3C}, rx[2];
    CHECK(spi_device_transfer(sd, tx, rx, 2) == 2, "spi transfer");
    spi_device_close(sd);
    CHECK(gpio_get_mode(8) == GPIO_IN, "spi close -> CE0 input");
    sd = spi_device_open("spi0.1", 500000, SPI_MODE_3);
    CHECK(sd && spi_device_write(sd, tx, 2) == 2, "spi0.1 mode 3");
    spi_device_close(sd);
    errno = 0;
    CHECK(!spi_device_open("spi1.0", 0, 0) && errno == ENOENT, "spi1.0 no");

    // softuart: TX と RX を同じ GPIO5 にして、送ったものを自分で受ける
    softuart_port *su = softuart_port_open("GPIO5", "GPIO5", 9600);
    CHECK(su != NULL, "softuart open GPIO5");
    CHECK(softuart_port_write(su, "Monocs", 6) == 6, "softuart write");
    char got[8] = {0};
    int gl = 0;
    for (int tries = 0; tries < 10 && gl < 6; tries++) {
        int r = softuart_port_read(su, got + gl, 6 - gl, 100);
        if (r > 0)
            gl += r;
    }
    CHECK(gl == 6 && !memcmp(got, "Monocs", 6) && softuart_port_errors(su) == 0, "softuart loop (%d \"%s\")", gl, got);
    softuart_port_close(su);
    errno = 0;
    CHECK(!softuart_port_open("GPIO14", NULL, 9600), "softuart GPIO14 no");
    errno = 0;
    CHECK(!softuart_port_open("UART0", NULL, 9600) && errno == ENOENT, "softuart UART0 no");
    printf("%d failed\n", fails);
    return fails != 0;
}
