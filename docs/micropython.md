# MicroPython で動かす

日本語 | [English](en/micropython.md)

[MicroPython](https://micropython.org/)（Python 3 の小さな実装）1.29.0 が Monocs で動きます。REPL、ファイル、`asyncio`、`_thread`、ソケット、`ssl`（https）、`machine`（ピン・I2C・SPI・PWM・UART・タイマー）が使えます。公開しているイメージ（Release。0.1.13 から）には初めから入っています。

## 入れる

Release のイメージなら、何もしなくても使えます。自分で作ったイメージに足すときは、PC（Raspberry Pi 5 など）で、このリポジトリから:

```sh
sh tools/port/micropython.sh                                    # 元のソースを取ってきて、build/port/micropython-monocs に集める
python3 tools/uart/nos.py pushdir build/port/micropython-monocs /root/apps/micropython
```

Monocs では名前だけで動きます。初めの 1 回はコンパイルに約 18 秒かかり（進み具合が出ます）、次からはすぐ始まります。

```sh
micropython                     # REPL（Ctrl-D で終わる）
micropython hello.py
micropython -m mip install logging    # ライブラリを入れる（要ネットワーク）
```

## ピン

ピンは、名前（`"GPIO17"`）でも番号（`17`）でも選べます。使えるのは GPIO0〜27 のうち、システムのコンソールが使う 14・15 を除くものです。

```python
import time
from machine import Pin

led = Pin("GPIO17", Pin.OUT)
button = Pin("GPIO27", Pin.IN, Pin.PULL_UP)
while button():                 # 押されるまで点滅
    led.toggle()
    time.sleep_ms(200)
led.off()
```

ピンの変化で関数を呼ぶ:

```python
button.irq(lambda pin: print("pressed"), Pin.IRQ_FALLING)
time.sleep(10)
```

- 関数は、Python の命令の間か、`time.sleep`・`asyncio`・`input()`・ソケットなどで待っている間に呼ばれます（ふつう 1ms 以内）。`hard=True` は受け付けるだけです。
- 変化はハードウェアが覚えるので、短いパルスも落としません。ただし、呼ばれる前に何回か続けて変わったものは 1 回になります。

## I2C・SPI

```python
from machine import I2C, SPI, Pin

i2c = I2C(1, freq=400000)       # SDA = GPIO2、SCL = GPIO3
print([hex(a) for a in i2c.scan()])
print(i2c.readfrom_mem(0x76, 0xD0, 1))

spi = SPI(0, baudrate=1000000, polarity=0, phase=0)     # SCK = GPIO11、MOSI = GPIO10、MISO = GPIO9
cs = Pin("GPIO8", Pin.OUT, value=1)     # CS は自分で動かす
cs(0); spi.write(b"\x9f"); print(spi.read(3)); cs(1)
```

- `readfrom_mem` などで、読む前に書けるのは 16 バイトまでです。
- ほかのピンで使うときは `SoftI2C`・`SoftSPI`（遅い）。

## PWM・UART

```python
from machine import PWM, UART

servo = PWM("GPIO18", freq=50, duty_ns=1500000)     # GPIO12・13・18・19
servo.deinit()

uart = UART(1, 9600, tx="GPIO5", rx="GPIO6", timeout=1000)      # 好きなピン 2 本
uart.write("hello\n")
print(uart.readline())
```

- PWM は、GPIO12 と 18、13 と 19 が、それぞれ同じ波になります。
- UART はソフトウェアで作るので、300〜115200bps の 8N1 だけです。受ける間、CPU のコアを 1 つ使います。

## タイマー

```python
from machine import Timer
t = Timer(-1, period=100, mode=Timer.PERIODIC, callback=lambda t: led.toggle())
time.sleep(5)
t.deinit()
```

`Pin.irq` と同じく、Python の命令の間に呼ばれます。

## 部品のドライバ

`neopixel`（WS2812）・`dht`（DHT11・22）・`onewire`・`ds18x20` が初めから入っています。

```python
import neopixel
from machine import Pin
np = neopixel.NeoPixel(Pin("GPIO21", Pin.OUT), 8)
np.fill((0, 0, 20)); np.write()
```

## ほかの MicroPython との違い

- 元は Unix 版です。`machine` には、Unix 版にあるもの（`mem8`・`Signal`・`time_pulse_us` など）と、上のものがあります。ADC・RTC・WDT・`network`・`bluetooth` はありません（ネットワークは Monocs がつなぐので、`socket` をそのまま使います）。
- `ffi`（共有ライブラリの関数を呼ぶ）はありません。
- ピンの設定は、プログラムが終わっても残ります。
- `machine.reset()` は Monocs を再起動します。

## 確かめる

```sh
sh tools/test/micropython/run.sh [hw]           # 公式の試験を Linux 版と比べる（先に LINUX=1 で作る）
sh tools/test/micropython/machine.sh [hw]       # machine（hw は何もつながない実機で）
python3 tools/test/micropython/repl.py          # REPL（実機）
```
