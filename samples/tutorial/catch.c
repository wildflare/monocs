// 9 章: 落ちてくる星を受けるゲーム（run -lncursesw catch.c）
// ← → で動く。* を受けると 1 点、X に当たると 1 つ減る（3 つ減ったら終わり）。q で終わる
#include <curses.h>
#include <locale.h>
#include <stdlib.h>
#include <time.h>

#define MAX_DROPS 32
#define TICK_MS 50               // 1 コマの長さ

struct drop {
    int x, y;
    int bad;                     // 1 なら X（よけるもの）
    int alive;
};

int main(void)
{
    setlocale(LC_ALL, "");    // ncurses が UTF-8 で出すように（Linux と同じ）
    initscr();
    cbreak();                    // キーを 1 つずつ（Enter を待たない）
    noecho();                    // 打ったキーを表示しない
    keypad(stdscr, TRUE);        // 矢印キーを KEY_LEFT などで受け取る
    curs_set(0);                 // カーソルを隠す
    timeout(TICK_MS);            // getch はキーを TICK_MS ミリ秒まで待つ（なければ ERR）
    if (has_colors()) {
        start_color();
        use_default_colors();
        init_pair(1, COLOR_YELLOW, -1);
        init_pair(2, COLOR_RED, -1);
        init_pair(3, COLOR_CYAN, -1);
    }
    srand((unsigned)time(NULL));

    int rows, cols;
    getmaxyx(stdscr, rows, cols);
    struct drop drops[MAX_DROPS] = {0};
    int px = cols / 2, score = 0, lives = 3, frame = 0;

    while (lives > 0) {
        int key = getch();
        if (key == 'q')
            break;
        if (key == KEY_LEFT && px > 1)
            px--;
        if (key == KEY_RIGHT && px < cols - 2)
            px++;

        if (frame % 6 == 0) {                         // ときどき新しく落とす
            for (int i = 0; i < MAX_DROPS; i++)
                if (!drops[i].alive) {
                    drops[i] = (struct drop){1 + rand() % (cols - 2), 1, rand() % 4 == 0, 1};
                    break;
                }
        }
        if (frame % 3 == 0) {                         // 3 コマに 1 回、1 段落ちる
            for (int i = 0; i < MAX_DROPS; i++) {
                struct drop *d = &drops[i];
                if (!d->alive)
                    continue;
                d->y++;
                if (d->y == rows - 1 && abs(d->x - px) <= 1) {   // 受けた（幅 3）
                    if (d->bad)
                        lives--;
                    else
                        score++;
                    d->alive = 0;
                } else if (d->y >= rows) {
                    d->alive = 0;
                }
            }
        }

        erase();                                      // 描き直す（送るのは前と違うところだけ）
        mvprintw(0, 0, "score %d  lives %d  (left/right to move, q to quit)", score, lives);
        for (int i = 0; i < MAX_DROPS; i++)
            if (drops[i].alive) {
                attron(COLOR_PAIR(drops[i].bad ? 2 : 1));
                mvaddch(drops[i].y, drops[i].x, drops[i].bad ? 'X' : '*');
                attroff(COLOR_PAIR(drops[i].bad ? 2 : 1));
            }
        attron(COLOR_PAIR(3));
        mvprintw(rows - 1, px - 1, "\\_/");
        attroff(COLOR_PAIR(3));
        refresh();
        frame++;
    }

    endwin();
    printf("score: %d\n", score);
    return 0;
}
