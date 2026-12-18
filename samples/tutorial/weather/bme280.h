// Reads a BME280 (temperature, humidity and pressure sensor) over I2C (chapter 6's bme280.c gathered into functions)
#ifndef BME280_H
#define BME280_H

// open: 0 on success, -1 on failure (reason in errno); bus NULL means the board's usual bus
int bme280_open(const char *bus, int addr);
// measure once: temperature (°C), humidity (%), pressure (hPa)
int bme280_read(double *temp, double *hum, double *press);
void bme280_close(void);

#endif
