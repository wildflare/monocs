// 計算した結果をグラフで見る: マークダウンの ```mermaid の形で書き出して、mdv に渡す
//   run /usr/share/samples/chart.c | mdv
//   run /usr/share/samples/chart.c > /tmp/a.md ; mdv /tmp/a.md
// 1000 ごとの素数の数を折れ線に、素数の下 1 桁を円グラフにする
#include <stdbool.h>
#include <stdio.h>

enum { PART = 1000, PARTS = 12, MAX = PART * PARTS };
static bool composite[MAX];

int main(void)
{
    int count[PARTS] = {0}, last[10] = {0};
    for (int i = 2; i < MAX; i++) {
        if (composite[i])
            continue;
        count[i / PART]++;
        last[i % 10]++;
        for (int j = i * 2; j < MAX; j += i)
            composite[j] = true;
    }

    printf("# %d までの素数\n\n", MAX);
    printf("```mermaid\nxychart-beta\n    title \"%d ごとの数\"\n    x-axis [", PART);
    for (int i = 0; i < PARTS; i++)
        printf("%s%d", i ? ", " : "", i * PART);
    printf("]\n    line [");
    for (int i = 0; i < PARTS; i++)
        printf("%s%d", i ? ", " : "", count[i]);
    printf("]\n```\n\n");

    printf("```mermaid\npie showData\n    title 下 1 桁\n");
    for (int i = 0; i < 10; i++)
        if (last[i] > 1)                // 2 と 5 は 1 つずつなので除く
            printf("    \"%d\" : %d\n", i, last[i]);
    printf("```\n");
}
