// Chapter 5: a 1 kHz square wave in software (run -lgpio square.c)
// Toggles GPIO17 every 0.5 ms (too fast to see the LED blink; it looks half as bright).
// The toggling runs in a thread (on another core) and measures how late it is relative to the scheduled times
#include <pthread.h>
#include <stdio.h>
#include <time.h>
#include <monocs_gpio.h>

#define LED_PIN "GPIO17"
#define HALF_NS 500000L      // half period 0.5 ms (period 1 ms = 1 kHz)
#define SECONDS 5

static gpio_line *led;
static long long worst_ns;

static long long ns_of(const struct timespec *t)
{
    return t->tv_sec * 1000000000LL + t->tv_nsec;
}

static void *wave(void *arg)
{
    (void)arg;
    struct timespec next, now;
    clock_gettime(CLOCK_MONOTONIC, &next);
    int on = 0;
    for (long i = 0; i < SECONDS * 1000000000L / HALF_NS; i++) {
        next.tv_nsec += HALF_NS;
        if (next.tv_nsec >= 1000000000L) {
            next.tv_nsec -= 1000000000L;
            next.tv_sec++;
        }
        clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &next, NULL);
        gpio_set(led, on = !on);
        clock_gettime(CLOCK_MONOTONIC, &now);
        if (ns_of(&now) - ns_of(&next) > worst_ns)
            worst_ns = ns_of(&now) - ns_of(&next);
    }
    return NULL;
}

int main(void)
{
    led = gpio_open(LED_PIN, GPIO_OUTPUT);
    if (!led) {
        perror(LED_PIN);
        return 1;
    }
    pthread_t t;
    if (pthread_create(&t, NULL, wave, NULL) != 0) {
        printf("no free core for the thread\n");
        return 1;
    }
    printf("1 kHz on %s for %d seconds...\n", LED_PIN, SECONDS);
    pthread_join(t, NULL);
    gpio_close(led);
    printf("each edge was late by %lld ns at most\n", worst_ns);
    return 0;
}
