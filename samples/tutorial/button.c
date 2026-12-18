// Chapter 4: reading a button (run -lgpio button.c)
// Wiring: one side of the button → header pin 13 (GPIO27), the other → pin 14 (GND). The LED stays as in chapter 3 (GPIO17)
#include <stdio.h>
#include <time.h>
#include <monocs_gpio.h>

#define BUTTON_PIN "GPIO27"
#define LED_PIN "GPIO17"

static void sleep_ms(int ms)
{
    struct timespec t = {ms / 1000, (long)(ms % 1000) * 1000000};
    nanosleep(&t, NULL);
}

int main(void)
{
    // Pressing the button connects it to GND (0). Turn on the internal pull-up so it reads 1 when not pressed
    gpio_line *button = gpio_open(BUTTON_PIN, GPIO_INPUT | GPIO_PULL_UP);
    gpio_line *led = gpio_open(LED_PIN, GPIO_OUTPUT);
    if (!button || !led) {
        perror("gpio_open");
        return 1;
    }
    printf("press the button 5 times (Ctrl-C to quit)\n");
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
    gpio_close(led);
    gpio_close(button);
    printf("done\n");
    return 0;
}
