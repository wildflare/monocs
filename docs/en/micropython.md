# Running MicroPython

[日本語](../micropython.md) | English

[MicroPython](https://micropython.org/) 1.29.0, a small implementation of Python 3, runs on Monocs. The REPL, files, `asyncio`, `_thread`, sockets, `ssl` (https) and `machine` (pins, I2C, SPI, PWM, UART, timers) work. The published image (Release, from 0.1.13) includes it.

## Install

With a Release image there is nothing to do. To add it to an image you built yourself, on a PC (a Raspberry Pi 5, for example), in this repository:

```sh
sh tools/port/micropython.sh                                    # fetches the source and collects it in build/port/micropython-monocs
python3 tools/uart/nos.py pushdir build/port/micropython-monocs /root/apps/micropython
```

On Monocs, it runs by its name. The first run compiles it, which takes about 18 seconds (the progress is shown); after that it starts at once.

```sh
micropython                     # the REPL (Ctrl-D ends it)
micropython hello.py
micropython -m mip install logging    # install a library (needs the network)
```

## Pins

Choose a pin by name (`"GPIO17"`) or by number (`17`). GPIO0 to 27 can be used, except 14 and 15, which the system console uses.

```python
import time
from machine import Pin

led = Pin("GPIO17", Pin.OUT)
button = Pin("GPIO27", Pin.IN, Pin.PULL_UP)
while button():                 # blink until pressed
    led.toggle()
    time.sleep_ms(200)
led.off()
```

Call a function when a pin changes:

```python
button.irq(lambda pin: print("pressed"), Pin.IRQ_FALLING)
time.sleep(10)
```

- The function is called between Python instructions, or while waiting in `time.sleep`, `asyncio`, `input()`, a socket and so on (usually within 1 ms). `hard=True` is accepted and ignored.
- The hardware remembers changes, so short pulses are not missed. Several changes before the call, however, count as one.

## I2C and SPI

```python
from machine import I2C, SPI, Pin

i2c = I2C(1, freq=400000)       # SDA = GPIO2, SCL = GPIO3
print([hex(a) for a in i2c.scan()])
print(i2c.readfrom_mem(0x76, 0xD0, 1))

spi = SPI(0, baudrate=1000000, polarity=0, phase=0)     # SCK = GPIO11, MOSI = GPIO10, MISO = GPIO9
cs = Pin("GPIO8", Pin.OUT, value=1)     # drive CS yourself
cs(0); spi.write(b"\x9f"); print(spi.read(3)); cs(1)
```

- Up to 16 bytes can be written before the read in `readfrom_mem` and similar calls.
- For other pins, use `SoftI2C` and `SoftSPI` (slow).

## PWM and UART

```python
from machine import PWM, UART

servo = PWM("GPIO18", freq=50, duty_ns=1500000)     # GPIO12, 13, 18 or 19
servo.deinit()

uart = UART(1, 9600, tx="GPIO5", rx="GPIO6", timeout=1000)      # any two pins
uart.write("hello\n")
print(uart.readline())
```

- PWM on GPIO12 and 18 is the same wave, and so is PWM on GPIO13 and 19.
- The UART is made in software: 300 to 115200 bps, 8N1 only. Receiving uses one CPU core.

## Timers

```python
from machine import Timer
t = Timer(-1, period=100, mode=Timer.PERIODIC, callback=lambda t: led.toggle())
time.sleep(5)
t.deinit()
```

As with `Pin.irq`, the function is called between Python instructions.

## Drivers for parts

`neopixel` (WS2812), `dht` (DHT11 and 22), `onewire` and `ds18x20` are built in.

```python
import neopixel
from machine import Pin
np = neopixel.NeoPixel(Pin("GPIO21", Pin.OUT), 8)
np.fill((0, 0, 20)); np.write()
```

## Differences from other MicroPython boards

- This is the Unix port. `machine` has what the Unix port has (`mem8`, `Signal`, `time_pulse_us` and so on) plus the above. There is no ADC, RTC, WDT, `network` or `bluetooth` (Monocs itself connects to the network, so just use `socket`).
- There is no `ffi` (calling functions in shared libraries).
- Pin settings remain after the program ends.
- `machine.reset()` restarts Monocs.

## Check

```sh
sh tools/test/micropython/run.sh [hw]           # compare the official tests with the Linux build (build with LINUX=1 first)
sh tools/test/micropython/machine.sh [hw]       # machine (hw: on the board with nothing connected)
python3 tools/test/micropython/repl.py          # the REPL (on the board)
```
