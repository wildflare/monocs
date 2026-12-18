// Chapter 6: reading temperature, humidity and pressure from a BME280 (run -li2c bme280.c [count])
// Wiring: VCC(VIN) → pin 1 (3.3V), GND → pin 9 (GND), SDA → pin 3 (GPIO2), SCL → pin 5 (GPIO3)
// The formulas are from 4.2.3 and 8.1 (floating-point version) of Bosch's BME280 datasheet (BST-BME280-DS002)
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <monocs_i2c.h>

#define BME280_BUS NULL      // the board's usual I2C bus ("i2c-1" on the Zero 2 W)
#define BME280_ADDR 0x76     // 0x77 for modules with SDO connected to 3.3V

// calibration values (written into each chip at the factory)
static struct {
    uint16_t t1;
    int16_t t2, t3;
    uint16_t p1;
    int16_t p2, p3, p4, p5, p6, p7, p8, p9;
    uint8_t h1, h3;
    int16_t h2, h4, h5;
    int8_t h6;
} cal;

static int read_calibration(i2c_device *s)
{
    uint8_t a[26], b[7];
    if (i2c_device_read_regs(s, 0x88, a, 26) < 0 || i2c_device_read_regs(s, 0xE1, b, 7) < 0)
        return -1;
#define U16(p) (uint16_t)((p)[0] | (p)[1] << 8)      // low byte first
    cal.t1 = U16(a + 0);
    cal.t2 = (int16_t)U16(a + 2);
    cal.t3 = (int16_t)U16(a + 4);
    cal.p1 = U16(a + 6);
    int16_t *p[] = {&cal.p2, &cal.p3, &cal.p4, &cal.p5, &cal.p6, &cal.p7, &cal.p8, &cal.p9};
    for (int i = 0; i < 8; i++)
        *p[i] = (int16_t)U16(a + 8 + i * 2);
    cal.h1 = a[25];
    cal.h2 = (int16_t)U16(b + 0);
    cal.h3 = b[2];
    cal.h4 = (int16_t)(b[3] << 4 | (b[4] & 0x0F));   // 12 bits
    cal.h5 = (int16_t)(b[5] << 4 | b[4] >> 4);
    cal.h6 = (int8_t)b[6];
    return 0;
}

// compute temperature (°C), pressure (hPa) and humidity (%) from the raw values (adc_*)
static void compensate(int32_t adc_t, int32_t adc_p, int32_t adc_h, double *temp, double *press, double *hum)
{
    double v1 = (adc_t / 16384.0 - cal.t1 / 1024.0) * cal.t2;
    double v2 = (adc_t / 131072.0 - cal.t1 / 8192.0) * (adc_t / 131072.0 - cal.t1 / 8192.0) * cal.t3;
    double t_fine = v1 + v2;
    *temp = t_fine / 5120.0;

    v1 = t_fine / 2.0 - 64000.0;
    v2 = v1 * v1 * cal.p6 / 32768.0;
    v2 = v2 + v1 * cal.p5 * 2.0;
    v2 = v2 / 4.0 + cal.p4 * 65536.0;
    v1 = (cal.p3 * v1 * v1 / 524288.0 + cal.p2 * v1) / 524288.0;
    v1 = (1.0 + v1 / 32768.0) * cal.p1;
    if (v1 == 0) {
        *press = 0;
    } else {
        double pa = 1048576.0 - adc_p;
        pa = (pa - v2 / 4096.0) * 6250.0 / v1;
        v1 = cal.p9 * pa * pa / 2147483648.0;
        v2 = pa * cal.p8 / 32768.0;
        pa = pa + (v1 + v2 + cal.p7) / 16.0;
        *press = pa / 100.0;
    }

    double h = t_fine - 76800.0;
    h = (adc_h - (cal.h4 * 64.0 + cal.h5 / 16384.0 * h)) *
        (cal.h2 / 65536.0 * (1.0 + cal.h6 / 67108864.0 * h * (1.0 + cal.h3 / 67108864.0 * h)));
    h = h * (1.0 - cal.h1 * h / 524288.0);
    *hum = h < 0 ? 0 : h > 100 ? 100 : h;
}

int main(int argc, char **argv)
{
    int count = argc > 1 ? atoi(argv[1]) : 5;
    i2c_device *s = i2c_device_open(BME280_BUS, BME280_ADDR, 100000);
    if (!s) {
        perror("i2c_device_open");
        return 1;
    }
    int id = i2c_device_read_reg(s, 0xD0);       // chip ID (0x60 for the BME280)
    if (id < 0) {
        perror("no answer from 0x76 (check the wiring, or try 0x77)");
        return 1;
    }
    if (id != 0x60) {
        printf("chip id 0x%02x: not a BME280 (0x58 is a BMP280, which has no humidity)\n", id);
        return 1;
    }
    if (read_calibration(s) < 0) {
        perror("calibration");
        return 1;
    }
    for (int i = 0; i < count; i++) {
        // measure once (forced mode): humidity, temperature and pressure once each (oversampling x1)
        i2c_device_write_reg(s, 0xF2, 0x01);     // ctrl_hum (write before ctrl_meas)
        i2c_device_write_reg(s, 0xF4, 0x25);     // ctrl_meas: temperature x1, pressure x1, forced
        struct timespec t = {0, 10000000};       // until the measurement is done (at most 9.3 ms)
        nanosleep(&t, NULL);
        uint8_t d[8];
        if (i2c_device_read_regs(s, 0xF7, d, 8) < 0) {
            perror("read");
            return 1;
        }
        int32_t adc_p = d[0] << 12 | d[1] << 4 | d[2] >> 4;
        int32_t adc_t = d[3] << 12 | d[4] << 4 | d[5] >> 4;
        int32_t adc_h = d[6] << 8 | d[7];
        double temp, press, hum;
        compensate(adc_t, adc_p, adc_h, &temp, &press, &hum);
        printf("%5.2f C  %6.1f %%  %7.2f hPa\n", temp, hum, press);
        if (i + 1 < count) {
            struct timespec w = {1, 0};
            nanosleep(&w, NULL);
        }
    }
    i2c_device_close(s);
    return 0;
}
