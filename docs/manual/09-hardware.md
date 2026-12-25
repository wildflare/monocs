# 9. ハードウェア

日本語 | [English](../en/manual/09-hardware.md)

コマンドで試し、ライブラリでプログラムにします。

```
          3.3V  [ 1] [ 2]  5V
 SDA1  GPIO2    [ 3] [ 4]  5V
 SCL1  GPIO3    [ 5] [ 6]  GND
       GPIO4    [ 7] [ 8]  GPIO14  TXD（コンソール）
          GND   [ 9] [10]  GPIO15  RXD（コンソール）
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

- 信号は **3.3V**。5V をつながない。1 本 16mA まで（LED には 330Ω ほどの抵抗）。
- GPIO14・15 はコンソールが使うので、使えない。

## GPIO（-lgpio）

```sh
gpio readall                   # 全部のピンの様子
gpio -g mode 17 out            # -g は GPIO の番号
gpio -g write 17 1
gpio -g mode 27 up             # プルアップ
gpio -g read 27
```

```c
#include <monocs_gpio.h>
gpio_line *led = gpio_open("GPIO17", GPIO_OUTPUT);
gpio_line *btn = gpio_open("GPIO27", GPIO_INPUT | GPIO_PULL_UP);
gpio_set(led, 1);
if (gpio_get(btn) == 0) { }                       // 押されている
gpio_wait(btn, GPIO_EDGE_FALLING, 5000);          // 押されるまで（5 秒まで）
gpio_close(led);
```

例: `run -lgpio /usr/share/samples/gpio_blink.c`

## I2C（-li2c）

```sh
i2cdetect -y 1                 # つながっている機器
i2cget -y 1 0x76 0xd0          # 読む
i2cset -y 1 0x76 0xf4 0x27     # 書く
```

```c
#include <monocs_i2c.h>
i2c_device *s = i2c_device_open(NULL, 0x76, 400000);     // NULL はふつうのバス（GPIO2・3）
int id = i2c_device_read_reg(s, 0xD0);                    // 失敗は -1
i2c_device_write_reg(s, 0xF4, 0x27);
uint8_t buf[6];
i2c_device_read_regs(s, 0xF7, buf, 6);
i2c_device_close(s);
```

## SPI（-lspi）

```sh
spi 0x9f -r 3                  # 送って 3 バイト受ける（-c CS、-s 速さ、-m モード）
```

```c
#include <monocs_spi.h>
spi_device *d = spi_device_open(NULL, 1000000, SPI_MODE_0);   // NULL は "spi0.0"（CE0）
uint8_t id[3];
spi_device_write_read(d, (uint8_t[]){0x9F}, 1, id, 3);
spi_device_close(d);
```

## UART（-lsoftuart）

好きなピンで使えます（8N1、300〜115200bps、4 つまで）。

```sh
softuart -b 9600 5 6           # TX=GPIO5、RX=GPIO6。Ctrl-] で終わる
```

```c
#include <monocs_softuart.h>
softuart_port *u = softuart_port_open("GPIO5", "GPIO6", 9600);
softuart_port_write(u, "AT\r\n", 4);
int c = softuart_port_getc(u, 1000);                      // 1 秒まで待つ
softuart_port_close(u);
```

## PWM（-lpwm）

GPIO12・18 と GPIO13・19 の 2 組で、同じ組の 2 本は同じ波になります。

```sh
pwm 18 1000 25                 # 1kHz・25%
pwm 18 servo 1500              # サーボを真ん中に
pwm 18 off
```

```c
#include <monocs_pwm.h>
pwm_channel *c = pwm_open("GPIO18");
pwm_set_period(c, 1000000, 250000);                       // 周期と High の時間（ns）
pwm_servo_us(c, 1500);
pwm_close(c);                                             // 閉じるまで、終わっても波は出続ける
```

## GPU

C のループに `#pragma omp target teams distribute parallel for` を付けて `run -fopenmp` で動かすと、GPU と CPU の速いほうを Monocs が選びます。GPU の小数は、最後の桁が CPU と少し違います。詳しくは [GPU の手引き](../qpu.md)。

```sh
run -fopenmp /usr/share/samples/omp_mandel.c
```

ライブラリの全部の関数は、`/usr/lib/名前/monocs_名前.h` にあります。
