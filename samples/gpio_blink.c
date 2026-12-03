// GPIO17（ヘッダーの 11 番）につないだ LED を 0.5 秒ごとに点滅させる。GPIO27（13 番）のボタン
// （押すと GND につながる）を押すと止まる。Ctrl-C でも止まる。
//   cc -o gpio_blink -lgpio /usr/share/samples/gpio_blink.c && ./gpio_blink [LED のピン [ボタンのピン]]
//   ピンは名前で（既定 GPIO17・GPIO27）。ほかの基板では、その基板のピンの名前を渡す
// LED は 330Ω ほどの抵抗を直列に入れて GPIO と GND の間に（3.3V。ピンあたり 16mA まで）
#include <stdio.h>
#include <monocs_gpio.h>

int main(int argc, char **argv)
{
    const char *led_name = argc > 1 ? argv[1] : "GPIO17";
    const char *button_name = argc > 2 ? argv[2] : "GPIO27";
    gpio_line *led = gpio_open(led_name, GPIO_OUTPUT);
    gpio_line *button = gpio_open(button_name, GPIO_INPUT | GPIO_PULL_UP);
    if (!led || !button) {
        perror(led ? button_name : led_name);
        return 1;
    }
    printf("blinking %s; press the button on %s (or Ctrl-C) to stop\n", led_name, button_name);
    // 待つ間にボタンの立ち下がりを見る（500ms で時間切れなら点滅を進める）
    int on = 0;
    while (gpio_wait(button, GPIO_EDGE_FALLING, 500) == 0)
        gpio_set(led, on = !on);
    gpio_close(led);
    gpio_close(button);
    printf("stopped\n");
    return 0;
}
