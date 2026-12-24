# 9. Hardware (GPIO, I2C, SPI, UART, PWM, GPU)

[日本語](../../manual/09-hardware.md) | English

Parts connected to the 40-pin header can be tried out with commands and driven from programs that use the libraries.
None of this is in the kernel: the libraries in `/usr/lib` (C source) read and write the registers directly.

## 9.1 Pinout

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

- Signals are **3.3 V**. Do not connect 5 V signals directly. Keep the current per pin at 16 mA or less (use a resistor of about 330 Ω with an LED).
- **GPIO14 and 15 are the console UART**, so the libraries cannot change them.
- See the current state with `gpio readall` (a table) or `pinctrl get`.

## 9.2 GPIO

Commands:

```sh
gpio readall                  # a table of all pins (BCM and wPi numbers, names, functions, values)
gpio -g mode 17 out           # -g uses BCM numbers (the default is WiringPi numbers; -1 uses header pin numbers)
gpio -g write 17 1
gpio -g read 27
gpio -g mode 27 up            # pull-up (down and tri too)
pinctrl set 17 op dh          # the same syntax as pinctrl on Raspberry Pi OS
pinctrl poll 27               # one line every time the value changes
watch -n 1 gpio readall       # redisplay every second
```

Library (`-lgpio`, `#include <monocs_gpio.h>`). The usual way is to open a pin by name (Monocs on other hardware runs the same code with only the names changed):

```c
gpio_line *led = gpio_open("GPIO17", GPIO_OUTPUT);                 // output (starts Low)
gpio_line *btn = gpio_open("GPIO27", GPIO_INPUT | GPIO_PULL_UP);   // input with pull-up
gpio_set(led, 1);                                                   // set High
if (gpio_get(btn) == 0) ...                                         // pressed
gpio_wait(btn, GPIO_EDGE_FALLING, 5000);                            // wait until pressed (up to 5 s)
gpio_close(led);                                                    // back to input
```

`gpio_line_name(i)` lists the usable names (`"GPIO0"` to `"GPIO27"`, except the console's GPIO14 and 15).

The Zero 2 W-specific way (with BCM numbers; to be removed some day):

| Function | Meaning |
|---|---|
| `gpio_mode(pin, GPIO_IN / GPIO_OUT / GPIO_ALT0–5)` | Function |
| `gpio_pull(pin, GPIO_PULL_OFF / DOWN / UP)` | Pull |
| `gpio_write(pin, 0/1)`, `gpio_read(pin)`, `gpio_toggle(pin)` | Reading and writing |
| `gpio_write_mask(mask, value)`, `gpio_read_all()` | Several at once |
| `gpio_wait_edge(pin, GPIO_EDGE_RISING / FALLING / BOTH, timeout_ms)` | Wait for a change (1: it came, 0: timed out) |
| `gpio_pin_ok(pin)` | Whether the pin may be changed |
| `gpio_pin_of(name)` | The number of a name such as `"GPIO17"`, or -1 |
| `gpio_header_pin(p)` | The GPIO number at pin p of the 40-pin header, or -1 for power and ground |

Example `/usr/share/samples/gpio_blink.c` (blinks an LED on GPIO17 and stops on a button on GPIO27):

```sh
cc -o blink -lgpio /usr/share/samples/gpio_blink.c && ./blink
```

## 9.3 I2C

Bus 1 is GPIO2 (SDA) and GPIO3 (SCL); bus 0 is GPIO0 and GPIO1.

```sh
i2cdetect -y 1                # addresses of connected devices (same syntax and output as i2c-tools)
i2cget -y 1 0x76 0xd0         # read a register
i2cset -y 1 0x76 0xf4 0x27    # write one
```

Library (`-li2c`, `#include <monocs_i2c.h>`). The usual way is to open each device by bus name and address:

```c
i2c_device *s = i2c_device_open(NULL, 0x76, 400000);   // NULL is this board's usual bus ("i2c-1")
int id = i2c_device_read_reg(s, 0xD0);                  // read 1 byte (-1 on failure)
i2c_device_write_reg(s, 0xF4, 0x27);
uint8_t buf[6];
i2c_device_read_regs(s, 0xF7, buf, 6);                  // read several (repeated start)
i2c_device_close(s);
```

Also `i2c_device_write`, `i2c_device_read`, `i2c_device_write_regs`, `i2c_bus_probe(bus, addr)` and `i2c_bus_name(i)`.

The Zero 2 W-specific way (with bus numbers; to be removed some day):

```c
i2c_open(1, 400000);                        // bus 1 at 400 kHz (0 means 100 kHz)
int id = i2c_read_reg(1, 0x76, 0xD0);       // read 1 byte (-1 on failure)
i2c_write_reg(1, 0x76, 0xF4, 0x27);
uint8_t buf[6];
i2c_read_regs(1, 0x76, 0xF7, buf, 6);       // read several (repeated start)
i2c_close(1);
```

Also `i2c_write`, `i2c_read`, `i2c_write_read`, `i2c_write_regs` and `i2c_probe`.
Repeated start has not yet been checked with a real device.

## 9.4 SPI

SPI0: MOSI GPIO10, MISO GPIO9, SCLK GPIO11, CE0 GPIO8, CE1 GPIO7.

```sh
spi 0x9f -r 3                 # send 0x9F and receive 3 bytes (an SPI flash ID, for example)
spi -c 1 -s 500000 -m 3 0x01 0x02     # CE1, 500 kHz, mode 3
```

Library (`-lspi`, `#include <monocs_spi.h>`). The usual way (choose the device by name; the same on other hardware):

```c
spi_device *d = spi_device_open(NULL, 1000000, SPI_MODE_0);   // NULL is this board's usual device ("spi0.0")
uint8_t id[3];
spi_device_write_read(d, (uint8_t[]){0x9F}, 1, id, 3);
spi_device_close(d);
```

Also `spi_device_transfer`, `spi_device_write`, `spi_device_read`, `spi_device_get_hz` and `spi_device_name(i)`. Names are the same as on Linux:
`"spi0.0"` and `"spi0.1"`. Modes are `SPI_MODE_0` to `3` (the same values as Linux's spidev).
The Zero 2 W-specific way (with CS numbers): `spi_open(cs, hz, mode)`, `spi_transfer(cs, tx, rx, len)`, `spi_write`, `spi_read`,
`spi_write_read`, `spi_close`.

## 9.5 Software UART

The real UART is used by the console, so there is a software UART that runs on any GPIO pins (8N1, 300–115200 bps, up to 4).

```sh
softuart -b 9600 5 6                  # like a terminal with TX=GPIO5 and RX=GPIO6 (end with Ctrl-])
softuart -b 9600 -x 'AT\r\n' 5 6      # send, and print what comes back within 0.5 s
```

Library (`-lsoftuart`). The usual way (choose the pins by name): `softuart_port *u = softuart_port_open("GPIO17", "GPIO27", 9600)`
(TX and RX; NULL is not used), `softuart_port_write` and `putc`, `softuart_port_read` and `getc` (with timeout_ms), `softuart_port_available`,
`softuart_port_errors`, `softuart_port_close`. The Zero 2 W-specific way (with pin numbers): `softuart_open(tx, rx, baud)` with
`softuart_write` and so on. Receiving runs in the background on one free core.

## 9.6 PWM

There are 2 hardware PWM channels (channel 0: GPIO12 and 18; channel 1: GPIO13 and 19).

```sh
pwm 18 1000 25                # 1 kHz at 25% on GPIO18
pwm 18 servo 1500             # a servo (50 Hz, 1.5 ms pulses)
pwm 18 off                    # stop
pwm                           # current settings
```

Library (`-lpwm`). The usual way is to open a pin by name:

```c
pwm_channel *c = pwm_open("GPIO18");
pwm_set_period(c, 1000000, 250000);   // period 1 ms (1 kHz), High for 0.25 ms
pwm_servo_us(c, 1500);                // a servo (50 Hz, 1.5 ms pulses)
pwm_close(c);                         // stop
```

The Zero 2 W-specific way (with BCM numbers): `pwm_set(pin, freq_hz, duty)` (duty from 0.0 to 1.0), `pwm_set_ns`, `pwm_servo(pin, us)`,
`pwm_set_polarity`, `pwm_off`, `pwm_get`. The waveform keeps going after the program ends (until `pwm_close` or `pwm_off` stops it).

A servo (SG90) has been checked with brown to GND (pin 6), red to 5 V (pin 2 or 4) and orange to GPIO18 (pin 12),
running `run -lpwm /usr/share/samples/servo.c`.

## 9.7 GPU (QPU)

The 12 QPUs, the compute processors of the GPU (VideoCore IV), can be used (since 2026-12-04). There are two ways.

- Put `#pragma omp target teams distribute parallel for` on a C loop and compile with `-fopenmp`.
  The compiler also produces GPU machine code, and at run time Monocs picks whichever of GPU and CPU is faster.
  The same source runs on the CPU on other machines. GPU floats differ slightly from the CPU's in the last digit.
- Write QPU assembly and run it with `-lqpu` (functions specific to the Zero 2 W).

It suits work with a lot of computation and little memory traffic. For the Mandelbrot set, assembly was about 21 times faster than one ARM core, and C with target about 14 times faster than 3 CPU cores (almost as fast as the assembly).
Inside a target loop you can use if, loops, break, continue, reductions, float / and sqrtf, int * / %, and reads and writes at scattered addresses.

```sh
run -fopenmp /usr/share/samples/omp_mandel.c  # Mandelbrot set (C with target; compares GPU and CPU times)
run -lqpu /usr/share/samples/qpu_mandel.c     # Mandelbrot set (compares QPU and ARM times)
run -fopenmp /usr/share/samples/mandel.c      # Explore the Mandelbrot set as a real picture (in a terminal with Sixel; arrows, +, -, 1-5)
run -lqpu /usr/share/samples/qpu_vec.c        # computation on a float array
```

How to write it: [the GPU guide](../qpu.md) (and the top of `/usr/lib/qpu/monocs_qpu.h`, whose comments are in Japanese). These functions are specific to the Zero 2 W and do not work on other hardware.

## 9.8 Things to watch out for

- The OS and applications run at the same privilege level, so you can also touch registers directly without the libraries ([programming guide](../programming-guide.md), chapter 14).
  But changing the Wi-Fi pins (GPIO34–41) or the SD card pins (GPIO48–53) stops the OS from working.
- There is no way yet to receive interrupts (edges are waited for by polling the event flag).
- A framework for resident drivers (sound, screens and so on) is planned to be built together with the first such driver (`/drivers`).
