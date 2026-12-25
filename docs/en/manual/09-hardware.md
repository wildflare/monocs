# 9. Hardware

[日本語](../../manual/09-hardware.md) | English

Try things with commands, then use the libraries in a program.

```
          3.3V  [ 1] [ 2]  5V
 SDA1  GPIO2    [ 3] [ 4]  5V
 SCL1  GPIO3    [ 5] [ 6]  GND
       GPIO4    [ 7] [ 8]  GPIO14  TXD (console)
          GND   [ 9] [10]  GPIO15  RXD (console)
       GPIO17   [11] [12]  GPIO18  PWM0
       GPIO27   [13] [14]  GND
       GPIO22   [15] [16]  GPIO23
          3.3V  [17] [18]  GPIO24
 MOSI  GPIO10   [19] [20]  GND
 MISO  GPIO9    [21] [22]  GPIO25
 SCLK  GPIO11   [23] [24]  GPIO8   CE0
          GND   [25] [26]  GPIO7   CE1
 SDA0  GPIO0    [27] [28]  GPIO1   SCL0
       GPIO5    [29] [30]  GND
       GPIO6    [31] [32]  GPIO12  PWM0
 PWM1  GPIO13   [33] [34]  GND
 PWM1  GPIO19   [35] [36]  GPIO16
       GPIO26   [37] [38]  GPIO20
          GND   [39] [40]  GPIO21
```

- The signals are **3.3 V**. Never connect 5 V. Up to 16 mA per pin (use a resistor of about 330 Ω for an LED).
- GPIO14 and 15 belong to the console and cannot be used.

## GPIO (-lgpio)

```sh
gpio readall                   # the state of all pins
gpio -g mode 17 out            # -g means GPIO numbers
gpio -g write 17 1
gpio -g mode 27 up             # pull-up
gpio -g read 27
```

```c
#include <monocs_gpio.h>
gpio_line *led = gpio_open("GPIO17", GPIO_OUTPUT);
gpio_line *btn = gpio_open("GPIO27", GPIO_INPUT | GPIO_PULL_UP);
gpio_set(led, 1);
if (gpio_get(btn) == 0) { }                       // pressed
gpio_wait(btn, GPIO_EDGE_FALLING, 5000);          // wait for a press (up to 5 seconds)
gpio_close(led);
```

Example: `run -lgpio /usr/share/samples/gpio_blink.c`

## I2C (-li2c)

```sh
i2cdetect -y 1                 # connected devices
i2cget -y 1 0x76 0xd0          # read
i2cset -y 1 0x76 0xf4 0x27     # write
```

```c
#include <monocs_i2c.h>
i2c_device *s = i2c_device_open(NULL, 0x76, 400000);     // NULL is the usual bus (GPIO2 and 3)
int id = i2c_device_read_reg(s, 0xD0);                    // -1 on failure
i2c_device_write_reg(s, 0xF4, 0x27);
uint8_t buf[6];
i2c_device_read_regs(s, 0xF7, buf, 6);
i2c_device_close(s);
```

## SPI (-lspi)

```sh
spi 0x9f -r 3                  # send, then receive 3 bytes (-c CS, -s speed, -m mode)
```

```c
#include <monocs_spi.h>
spi_device *d = spi_device_open(NULL, 1000000, SPI_MODE_0);   // NULL is "spi0.0" (CE0)
uint8_t id[3];
spi_device_write_read(d, (uint8_t[]){0x9F}, 1, id, 3);
spi_device_close(d);
```

## UART (-lsoftuart)

Works on any pins (8N1, 300 to 115200 bps, up to four).

```sh
softuart -b 9600 5 6           # TX=GPIO5, RX=GPIO6. Ctrl-] quits
```

```c
#include <monocs_softuart.h>
softuart_port *u = softuart_port_open("GPIO5", "GPIO6", 9600);
softuart_port_write(u, "AT\r\n", 4);
int c = softuart_port_getc(u, 1000);                      // wait up to 1 second
softuart_port_close(u);
```

## PWM (-lpwm)

There are two channels, GPIO12/18 and GPIO13/19. The two pins of a channel carry the same wave.

```sh
pwm 18 1000 25                 # 1 kHz, 25%
pwm 18 servo 1500              # servo to the center
pwm 18 off
```

```c
#include <monocs_pwm.h>
pwm_channel *c = pwm_open("GPIO18");
pwm_set_period(c, 1000000, 250000);                       // period and high time (ns)
pwm_servo_us(c, 1500);
pwm_close(c);                                             // until you close it, the wave goes on even after the program ends
```

## GPU

Put `#pragma omp target teams distribute parallel for` on a C loop and run it with `run -fopenmp`; Monocs picks the faster of the GPU and the CPU. Floating-point results from the GPU differ slightly from the CPU in the last digit. See the [GPU guide](../qpu.md).

```sh
run -fopenmp /usr/share/samples/omp_mandel.c
```

All the functions of a library are in `/usr/lib/NAME/monocs_NAME.h`.
