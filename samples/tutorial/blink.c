// Chapter 3: blinking an LED (run -lgpio blink.c)
// Wiring: header pin 11 (GPIO17) → 330Ω → LED long leg, LED short leg → pin 9 (GND)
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
