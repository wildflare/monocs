# 6. Reading a sensor

[日本語](../../tutorial/06-sensor.md) | English

In this chapter you connect a BME280 temperature, humidity and pressure sensor over I2C and read its values. I2C is a way of communicating often used with sensors, in which many devices share two wires (SDA and SCL).

Parts: a BME280 module (one that works at 3.3 V), 4 jumper wires.

> The output with the sensor connected has not yet been checked on the real board (it will be checked, and this page corrected, when the parts arrive). The behavior without a sensor has been checked.

## 6.1 Wiring

| BME280 module | Zero 2 W header |
|---|---|
| VCC (VIN) | Pin 1 (3.3 V) |
| GND | Pin 9 (GND) |
| SDA | Pin 3 (GPIO2, I2C SDA) |
| SCL | Pin 5 (GPIO3, I2C SCL) |

Depending on the module, there are also CSB and SDO pins. CSB can be left unconnected (when using I2C). SDO sets the device address (0x76 if it is connected to GND or left unconnected, 0x77 if connected to 3.3 V; this differs between modules, so check with `i2cdetect` below).

Most 5 V modules also work when connected to 3.3 V, but do not use one that sends 5 V signals back to the Zero 2 W's pins.

## 6.2 Finding the device (i2cdetect)

```sh
i2cdetect -y 1
```

This prints a table of the addresses of the devices on I2C bus 1 (the same command as Linux's i2c-tools). If the BME280 is connected, `76` or `77` appears.

```
     0  1  2  3  4  5  6  7  8  9  a  b  c  d  e  f
00:                         -- -- -- -- -- -- -- --
...
70: -- -- -- -- -- -- 76 --
```

If nothing appears, check the wiring (especially SDA and SCL swapped, and 3.3 V and GND).

Read the chip ID.

```sh
i2cget -y 1 0x76 0xd0     # 0x60 means BME280 (0x58 is the BMP280, its sibling without humidity)
```

## 6.3 Reading from a program

This is `bme280.c` (just the important part; the whole file is `samples/tutorial/bme280.c`).

```c
#define BME280_BUS NULL      // the board's usual I2C bus ("i2c-1" on the Zero 2 W)
#define BME280_ADDR 0x76     // 0x77 if i2cdetect shows 77

i2c_device *s = i2c_device_open(BME280_BUS, BME280_ADDR, 100000);   // 100 kHz
int id = i2c_device_read_reg(s, 0xD0);          // the chip ID (0x60 for the BME280)
read_calibration(s);                            // read the calibration values
...
i2c_device_write_reg(s, 0xF2, 0x01);            // humidity once
i2c_device_write_reg(s, 0xF4, 0x25);            // temperature and pressure once, measure now (forced mode)
(wait 10 ms)
uint8_t d[8];
i2c_device_read_regs(s, 0xF7, d, 8);            // the raw measurements (pressure, temperature, humidity)
compensate(...);                                // raw values + calibration → °C, %, hPa
printf("%5.2f C  %6.1f %%  %7.2f hPa\n", temp, hum, press);
```

```sh
run -li2c bme280.c        # 5 times, once a second
run -li2c bme280.c 60     # 60 times
```

Each line shows the temperature (°C), humidity (%) and pressure (hPa). If you pinch the sensor with your fingers, the temperature and humidity should go up.

- `i2c_device_open(BUS, ADDRESS, SPEED)` opens the device. Passing NULL as the bus means the board's usual bus (`"i2c-1"` on the Zero 2 W). The `i2c_device *` it returns is the "handle" for that device.
- `i2c_device_read_reg(s, REG)` reads one byte, `i2c_device_read_regs(s, REG, BUFFER, LENGTH)` reads several, and `i2c_device_write_reg(s, REG, VALUE)` writes. On failure they return -1 with the reason in errno (ENXIO means "no device answers at that address").
- Run with `-li2c`.

Run without a sensor, it prints this and ends (output checked on the real board).

```
/root/tut> run -li2c bme280.c
no answer from 0x76 (check the wiring, or try 0x77): No such device or address
```

## 6.4 Registers and calibration

Almost all I2C sensors are used the same way.

- Inside the device there is a row of numbered one-byte boxes (**registers**).
- Writing to configuration registers changes its behavior (on the BME280, writing to 0xF2 and 0xF4 starts a measurement).
- Reading the result registers gives the measured values (the 8 bytes at 0xF7–0xFE).

Which register does what is written in the device's documentation (the datasheet). On the BME280 the raw values cannot be used as they are: they are recalculated using calibration values written into each chip at the factory (0x88–0xA1 and 0xE1–0xE7) (`compensate`; the formulas are those in the datasheet).

## 6.5 Try it

- Read once a minute for an hour and watch how the pressure changes (adapt `run -li2c bme280.c 60`, making the `nanosleep` 60 s).
- Turn on the LED (chapter 3) when the temperature goes above 28 °C (add `-lgpio` too).
- Append "time,temperature,humidity,pressure" lines to a file (`/root/tut/log.csv`) and load it into a spreadsheet on your PC.

## Summary

- Find I2C devices with `i2cdetect`, open them with `i2c_device_open`, and read and write their registers. Run with `-li2c`.
- What to write and read where is written in the device's datasheet.

Next is [7. Using all the cores](07-cores.md).
