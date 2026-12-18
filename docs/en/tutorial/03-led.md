# 3. Blinking an LED

[日本語](../../tutorial/03-led.md) | English

In this chapter you connect an LED to a pin on the Zero 2 W and make it blink from a C program. It is the "Hello, World" of electronics.

Parts: a breadboard, 2 jumper wires (male-female), 1 LED, 1 330 Ω resistor.

## 3.1 Pin names and numbers

The 40 pins along the edge of the Zero 2 W (the header) have two kinds of names.

- **Header pin numbers** (1–40): positions on the board. Pin 1 is the pin in the corner with the square mark; odd numbers are in the inner row and even numbers in the outer row.
- **GPIO names** (such as `GPIO17`): the names you use in programs.

`gpio readall` shows how they match.

```
/root/tut> gpio readall
 +-----+-----+---------+------+---+---Pi Z2W-+---+------+---------+-----+-----+
 | BCM | wPi |   Name  | Mode | V | Physical | V | Mode | Name    | wPi | BCM |
 +-----+-----+---------+------+---+----++----+---+------+---------+-----+-----+
 |     |     |    3.3v |      |   |  1 || 2  |   |      | 5v      |     |     |
 |   2 |   8 |   SDA.1 | ALT0 | 1 |  3 || 4  |   |      | 5v      |     |     |
 |   3 |   9 |   SCL.1 | ALT0 | 1 |  5 || 6  |   |      | 0v      |     |     |
 |   4 |   7 | GPIO. 7 |   IN | 1 |  7 || 8  | 1 | ALT0 | TxD     | 15  | 14  |
 |     |     |      0v |      |   |  9 || 10 | 1 | ALT0 | RxD     | 16  | 15  |
 |  17 |   0 | GPIO. 0 |   IN | 0 | 11 || 12 | 0 | IN   | GPIO. 1 | 1   | 18  |
...
```

The `Physical` column is the header number and the `BCM` column is the GPIO number. For example, pin 11 is GPIO17 and pin 9 is `0v` (GND). `Mode` is the current direction (IN = input, OUT = output) and `V` the current value (0 or 1).

**Be careful**
- The pins work at 3.3 V. Never connect a 5 V pin (pins 2 and 4) to a GPIO pin. It will be damaged.
- Each pin can supply about 16 mA at most. Always put a resistor in series with an LED.
- GPIO14 and GPIO15 (pins 8 and 10) are used by the Monocs console and cannot be used.

## 3.2 Wiring

```
header pin 11 (GPIO17) ─── 330 Ω ─── LED long leg (+)
                                     LED short leg (-) ─── header pin 9 (GND)
```

An LED has a direction. Put the long leg on the resistor side and the short leg on the GND side. A resistor has no direction.

## 3.3 Checking with commands

Before writing a program, check the wiring with commands.

```sh
gpio -g mode 17 out     # make GPIO17 an output (-g means "BCM numbers")
gpio -g write 17 1      # High (3.3 V) → the LED lights
gpio -g write 17 0      # Low (0 V) → it goes off
gpio -g mode 17 in      # back to an input
```

If it does not light, check the direction of the LED and the number of the pin you used.

## 3.4 Blinking from a program

This is `blink.c`.

```c
#include <stdio.h>
#include <time.h>
#include <monocs_gpio.h>

#define LED_PIN "GPIO17"     // change this if you used another pin

static void sleep_ms(int ms)
{
    struct timespec t = {ms / 1000, (long)(ms % 1000) * 1000000};
    nanosleep(&t, NULL);
}

int main(void)
{
    gpio_line *led = gpio_open(LED_PIN, GPIO_OUTPUT);
    if (!led) {
        perror(LED_PIN);
        return 1;
    }
    for (int i = 0; i < 10; i++) {
        gpio_set(led, 1);    // on
        sleep_ms(500);
        gpio_set(led, 0);    // off
        sleep_ms(500);
    }
    gpio_close(led);
    printf("done\n");
    return 0;
}
```

It uses the GPIO library, so run it with `-lgpio`.

```sh
run -lgpio blink.c
```

If the LED blinks 10 times, half a second each, and `done` is printed, it worked.

- `gpio_open(NAME, GPIO_OUTPUT)` opens a pin as an output. The `gpio_line *` it returns is a "handle" for the pin, just like `FILE *` for a file. If it cannot be opened, it returns NULL and `perror` shows why (an unknown name, a pin that cannot be used).
- `gpio_set(led, 1)` makes it High (3.3 V) and `0` makes it Low (0 V).
- `gpio_close` turns it back into an input.

Pins are chosen by name (`"GPIO17"`) rather than by number so that, if Monocs is moved to other hardware, the same program works by changing only the name. Collect the names in `#define`s at the top of the program, and there is only one place to change.

If you forget `-lgpio`, the error saying `monocs_gpio.h` cannot be found comes with a hint to add `-lgpio`. If writing it every time gets tedious, you can set it in a Makefile (chapter 11).

## 3.5 Try it

- Change the blinking speed (the numbers given to `sleep_ms`).
- Send SOS in Morse code (3 short, 3 long, 3 short). Short flashes of 200 ms and long flashes of 600 ms are easy to tell apart.

## Summary

- Choose pins by name (`GPIO17`). `gpio readall` shows how they match the header numbers.
- Open with `gpio_open`, set High and Low with `gpio_set`, close with `gpio_close`. Run with `-lgpio`.
- Put a resistor in series with an LED. Do not connect 5 V.

Next is [4. Reading a button](04-button.md).
