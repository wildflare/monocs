// 4 章: ボタンを読む（run -lgpio button.c）
// つなぎ方: ボタンの片方 → ヘッダーの 13 番（GPIO27）、もう片方 → 14 番（GND）。LED は 3 章のまま（GPIO17）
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
    // ボタンは押すと GND（0）につながる。押していないときに 1 になるよう、中のプルアップを入れる
    gpio_line *button = gpio_open(BUTTON_PIN, GPIO_INPUT | GPIO_PULL_UP);
    gpio_line *led = gpio_open(LED_PIN, GPIO_OUTPUT);
    if (!button || !led) {
        perror("gpio_open");
        return 1;
    }
    printf("press the button 5 times (Ctrl-C to quit)\n");
    int count = 0, on = 0;
    while (count < 5) {
        gpio_wait(button, GPIO_EDGE_FALLING, -1);   // 1 → 0（押した）まで待つ
        sleep_ms(20);                               // 接点がばたつく（チャタリング）間は見ない
        if (gpio_get(button) != 0)
            continue;                               // もう 1 に戻っていた: 雑音
        count++;
        gpio_set(led, on = !on);
        printf("pressed %d\n", count);
        while (gpio_get(button) == 0)               // 離すまで待つ
            sleep_ms(10);
        sleep_ms(20);
    }
    gpio_close(led);
    gpio_close(button);
    printf("done\n");
    return 0;
}
