# Monocs Tutorial (English)

[日本語](../../tutorial/README.md) | English

A hands-on tutorial that starts with writing and running C programs on Monocs, goes on to connecting LEDs, buttons and sensors, and ends with building "a device that shows sensor readings in a web browser as soon as it is powered on".

- Who it is for: people who can write a little C (who know `printf`, `for`, functions and pointers). You do not need to know Monocs or electronics on the Raspberry Pi.
- Each chapter takes about 15–30 minutes, and in each one you build and run one thing.
- The sample sources are in `/usr/share/samples/tutorial/` on the SD card (`samples/tutorial/` in the repository). Their comments and a few messages are in Japanese; the listings in this English tutorial have English comments.
- The details are in the [reference manual](../manual/README.md). Programming quirks and pitfalls are in the [programming guide](../../programming-guide.md) (Japanese).

This English version is a translation of the Japanese tutorial, which is the original. When the two differ, the Japanese version is the newer one.

## Contents

| Chapter | What you build | What you learn | Parts |
|---|---|---|---|
| [0. Before you start](00-start.md) | (setup) | Booting, connecting with ssh, a working folder | None |
| [1. Your first C](01-hello.md) | hello, a multiplication table | `run`, reading errors, editing while it runs with `run -w` | None |
| [2. When it crashes](02-crash.md) | A program that crashes on purpose | The crash line, seeing variables with `run -g`, Ctrl-C, the `run -d` debugger | None |
| [3. Blinking an LED](03-led.md) | A blinking LED | Wiring, `-lgpio`, `gpio readall`, `watch` | LED, resistor |
| [4. Reading a button](04-button.md) | Counting presses | Inputs and pull-ups, waiting for changes (edges) | Tactile switch |
| [5. Running on a precise period](05-timing.md) | A 1 kHz square wave, a servo | `clock_nanosleep`, cores that are never interrupted | SG90 |
| [6. Reading a sensor](06-sensor.md) | Showing temperature, humidity and pressure | I2C, `i2cdetect` | BME280 |
| [7. Using all the cores](07-cores.md) | Counting primes | pthreads, OpenMP, `time` | None |
| [8. Computing on the GPU](08-gpu.md) | The Mandelbrot set | `#pragma omp target` | None |
| [9. A program with a screen](09-curses.md) | A small game | curses, reading keys | None |
| [10. Going online](10-network.md) | Sensor readings in a web browser | A small HTTP server, `curl` | (parts from chapter 6) |
| [11. Running all the time](11-service.md) | Turning chapter 10 into a device that starts at power-on | `make`, `/root/apps`, services | (parts from chapter 6) |

(What happens with parts connected — the LED, button, servo and sensor in chapters 3–6, and what starts at boot in chapter 11 — will be checked on the real board once the parts arrive. Everything that can be done without parts has been checked on the board.)

## Parts

Chapters that need parts are written so that you can read on without them. If you want to get them, these are what you need (all available from electronics shops and online).

| Part | Quantity | Chapters |
|---|---|---|
| Breadboard | 1 | 3–6 |
| Jumper wires (male-female and male-male) | 10 of each | 3–6 |
| LED (red or similar, 5 mm or 3 mm) | 1 | 3, 4 |
| 330 Ω resistor | 1 | 3, 4 |
| Tactile switch | 1 | 4 |
| SG90 servo | 1 | 5 |
| BME280 module (usable over I2C, works at 3.3 V) | 1 | 6, 10, 11 |

If the 40-pin header of your Zero 2 W has no pins, you need to solder a pin header on.
