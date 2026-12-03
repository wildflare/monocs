// BME280（温度・湿度・気圧のセンサー）を I2C で読む（6 章の bme280.c を関数にまとめたもの）
#ifndef BME280_H
#define BME280_H

// 開く。0 で成功、-1 で失敗（errno に理由）。bus は NULL でその基板のふつうのバス
int bme280_open(const char *bus, int addr);
// 1 回測る。温度（℃）・湿度（%）・気圧（hPa）
int bme280_read(double *temp, double *hum, double *press);
void bme280_close(void);

#endif
