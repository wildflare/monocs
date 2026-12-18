# 4. Reading a button

[日本語](../../tutorial/04-button.md) | English

In this chapter you connect a button (a tactile switch) and count how many times it is pressed. You learn how to use a pin as an "input", and about the quirk that comes with every button (contact bounce).

Parts: the LED and resistor from chapter 3, 1 tactile switch, 2 jumper wires.

## 4.1 Wiring

```
header pin 13 (GPIO27) ─── button ─── header pin 14 (GND)
```

Leave the LED from chapter 3 (GPIO17) connected.

A tactile switch has 4 legs, but they are connected inside in pairs. Plug it in across the groove of the breadboard and use two diagonally opposite legs; that way it is hard to get wrong.

## 4.2 Pull-ups

When the button is pressed, GPIO27 is connected to GND (0 V). But what voltage is it at when the button is not pressed? A pin that is connected to nothing has no defined value (noise around it makes it read 0 or 1).

So a resistor inside the pin pulls it weakly towards 3.3 V. This is called a **pull-up**.

- Not pressed: 1, because of the pull-up
- Pressed: 0, connected to GND

Check it with commands.

```sh
gpio -g mode 27 up      # input with pull-up
gpio -g read 27         # 1 when not pressed; 0 if you type this while holding it
pinctrl poll 27         # prints a line every time the value changes (end with Ctrl-C)
```

## 4.3 Counting presses

This is `button.c` (just the important part).

```c
#define BUTTON_PIN "GPIO27"
#define LED_PIN "GPIO17"

gpio_line *button = gpio_open(BUTTON_PIN, GPIO_INPUT | GPIO_PULL_UP);
gpio_line *led = gpio_open(LED_PIN, GPIO_OUTPUT);

int count = 0, on = 0;
while (count < 5) {
    gpio_wait(button, GPIO_EDGE_FALLING, -1);   // wait for 1 → 0 (pressed)
    sleep_ms(20);                               // ignore the contacts while they bounce
    if (gpio_get(button) != 0)
        continue;                               // already back to 1: noise
    count++;
    gpio_set(led, on = !on);
    printf("pressed %d\n", count);
    while (gpio_get(button) == 0)               // wait until it is released
        sleep_ms(10);
    sleep_ms(20);
}
```

```
/root/tut> run -lgpio button.c
press the button 5 times (Ctrl-C to quit)
pressed 1
pressed 2
pressed 3
pressed 4
pressed 5
done
```

Each press turns the LED on or off.

- `gpio_open(NAME, GPIO_INPUT | GPIO_PULL_UP)` opens the pin as an input with a pull-up.
- `gpio_get(button)` reads the current value (0 or 1).
- `gpio_wait(button, GPIO_EDGE_FALLING, -1)` waits until the value changes from 1 to 0 (a **falling edge**). The last argument is how long to wait in milliseconds; -1 means forever. If the time runs out, it returns 0. From 0 to 1 is `GPIO_EDGE_RISING` (a rising edge), and both is `GPIO_EDGE_BOTH`.

## 4.4 Contact bounce

The metal contacts inside a button touch and separate repeatedly for a few milliseconds at the moment it is pressed and released. This is called **bounce** (in Japanese, "chattering"). If you count every change, a single press is counted as 2 or 3.

`button.c` waits 20 ms after it sees a change, reads the value again to confirm, and does not count the next press until the button is released. Changes during the bounce are not counted, and momentary noise is ignored too.

If you delete the two `sleep_ms(20)` calls and try it, a single press should sometimes advance the count by 2 or more (how often depends on the button).

## 4.5 About waiting

While `gpio_wait` waits, it keeps checking the pin (the CPU does not rest). On Monocs the program has the core to itself, so this does not slow down other programs, and changes are noticed immediately. On the other hand, if you want to get other work done while waiting for the button, use a short wait (say 10 ms) and do the other work each time it runs out.

```c
while (count < 5) {
    if (gpio_wait(button, GPIO_EDGE_FALLING, 10) == 0) {
        // not pressed in the last 10 ms: other work (blinking an LED, etc.)
        continue;
    }
    ...
}
```

## 4.6 Try it

- Make the LED light only while the button is held (hint: keep passing the value of `gpio_get` to `gpio_set`).
- Do different things for a long press (1 s or more) and a short press (hint: take the times of pressing and releasing with `clock_gettime(CLOCK_MONOTONIC, …)` and subtract).

## Summary

- Inputs use `GPIO_INPUT`. Give a button a pull-up (`GPIO_PULL_UP`); pressing it gives 0.
- Wait for changes (edges) with `gpio_wait`.
- Prevent bounce by waiting a little and reading again.

Next is [5. Running on a precise period](05-timing.md).
