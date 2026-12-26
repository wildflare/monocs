# 5. Running on a precise period

[日本語](../../tutorial/05-timing.md) | English

Reading a sensor 100 times a second, driving a motor at fixed intervals: "work on a fixed period" like this comes up often in electronics. In this chapter you see how to write code that keeps a period precisely, and why Monocs is good at it.

Parts: the LED from chapter 3. Section 5.4 uses an SG90 servo.

## 5.1 How you sleep shifts the period

`period.c` repeats "do 0.2 ms of work, then wait 1 ms" 1000 times, written in two ways. It should finish in 1 s.

```
/root/tut> run period.c
sleep 1ms each time : 1200 ms for 1000 periods
sleep until the time: 1000 ms for 1000 periods (late by 260 ns at most)
```

**The first way (sleep 1 ms after each piece of work)**

```c
for (int i = 0; i < COUNT; i++) {
    work();
    struct timespec d = {0, PERIOD_NS};
    nanosleep(&d, NULL);
}
```

Each period becomes "the time of the work + 1 ms", the delay builds up by 0.2 ms every time, and it took 1.2 s.

**The second way (decide the time to wake up next, and sleep until then)**

```c
struct timespec next;
clock_gettime(CLOCK_MONOTONIC, &next);
for (int i = 0; i < COUNT; i++) {
    add_ns(&next, PERIOD_NS);                                   // next time = previous time + 1 ms
    clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &next, NULL);
    work();
}
```

With `TIMER_ABSTIME`, `clock_nanosleep` sleeps "until this time". Even when the work takes time, the next time is 1 ms after the previous one, so delays do not build up. It finished in exactly 1.0 s.

This is written the same way on Linux (POSIX functions), and it is the basic way to write periodic work.

## 5.2 How precise is it?

`late by 260 ns at most` is "the largest delay between the scheduled time and the time it actually woke up". Out of 1000 times, the worst was 0.26 microseconds.

Here is a comparison with Linux (Raspberry Pi OS) on the same Zero 2 W, measured the same way ([docs/en/timing.md](../timing.md); the largest delay over 30 s at 1 ms intervals, in microseconds).

| | Idle | Sending files over Wi-Fi continuously |
|---|---|---|
| Monocs | 0.16 | 0.73 |
| Linux (as is) | 102 | 5,234 |
| Linux (real-time priority + an isolated core) | 23 | 78 |

Monocs is precise because it is built simply.

- Only one program runs at a time, and it has its cores to itself. It never gives its turn to another program.
- Background work such as networking runs on a separate core (core 3).
- Threads get a whole free core (core 1 or 2), and no interrupts go to that core.

## 5.3 A 1 kHz square wave

`square.c` toggles the LED pin every 0.5 ms (a period of 1 ms = a 1 kHz square wave). The toggling runs in a thread.

```c
static void *wave(void *arg)
{
    struct timespec next;
    clock_gettime(CLOCK_MONOTONIC, &next);
    int on = 0;
    for (long i = 0; i < SECONDS * 1000000000L / HALF_NS; i++) {
        (add 0.5 ms to next)
        clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &next, NULL);
        gpio_set(led, on = !on);
    }
    return NULL;
}
...
pthread_create(&t, NULL, wave, NULL);
pthread_join(t, NULL);
```

```
/root/tut> run -lgpio square.c
1 kHz on GPIO17 for 5 seconds...
each edge was late by 468 ns at most
```

The LED changes too fast to look like blinking; it looks about half as bright. Over the 10,000 toggles in 5 s, the worst delay was 0.5 microseconds.

When you create a thread with `pthread_create`, Monocs gives it a free core (more in chapter 7). If you leave periodic work to a thread, main can do other work (the display, the network).

**The core while it waits**: Monocs lets the core sleep for most of the wait and watches the clock only for the last 10 µs or so, to come back exactly on time. Even with work every 1 ms, the core rests about 98% of the time.

## 5.4 Driving a servo (hardware PWM)

The angle of a servo motor (SG90) is set by the width of a pulse sent every 20 ms (about 0.5 ms for 0 degrees, about 2.4 ms for 180 degrees). A fixed waveform like this can be produced continuously by a circuit called **PWM**, without the CPU toggling the pin.

Wiring:

```
SG90 brown (GND)    → header pin 6 (GND)
SG90 red (5V)       → header pin 2 (5V)
SG90 orange (signal) → header pin 12 (GPIO18)
```

`servo_angle.c` (just the important part):

```c
#define SERVO_PIN "GPIO18"   // a pin that can output PWM

static int pulse_of(int deg)
{
    return 500 + (2400 - 500) * deg / 180;
}
...
pwm_channel *servo = pwm_open(SERVO_PIN);
pwm_servo_us(servo, pulse_of(deg));     // 50 Hz, High for pulse_of(deg) microseconds
...
pwm_close(servo);                       // stop the pulses (the servo goes limp)
```

```
/root/tut> run -lpwm servo_angle.c
 90 degrees (1450 us)
  0 degrees (500 us)
180 degrees (2400 us)
 90 degrees (1450 us)
/root/tut> run -lpwm servo_angle.c 45 135
```

Only certain pins can output PWM (on the Zero 2 W: GPIO12, GPIO13, GPIO18 and GPIO19). The PWM wave does not stop when the program ends. Stop it with `pwm_close` or with the shell command `pwm 18 off`.

If the servo buzzes at the ends (0 or 180 degrees), those positions are outside its range. Move `pulse_of`'s 500 and 2400 slightly inwards (such as 600 and 2300).

## 5.5 Try it

- Change `HALF_NS` in `square.c` and check that the brightness does not change (only the period does). What happens if you change the ratio of the High time to the Low time? (Hint: use two different waits.)
- Make the servo move 45 degrees further each time the button (chapter 4) is pressed.

## Summary

- For periodic work, decide the next time and wait with `clock_nanosleep(…, TIMER_ABSTIME, …)`.
- Programs on Monocs have their cores to themselves, so periodic delays stay under 1 microsecond: two orders of magnitude less than a carefully tuned Linux.
- Leave fixed waveforms to PWM (`pwm_open`, `pwm_servo_us`).

Next is [6. Reading a sensor](06-sensor.md).
