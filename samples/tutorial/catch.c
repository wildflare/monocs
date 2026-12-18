// Chapter 9: a game of catching falling stars (run -lncursesw catch.c)
// Move with ← →. Catching * scores 1, hitting X loses a life (the game ends after 3). q quits
#include <curses.h>
#include <locale.h>
#include <stdlib.h>
#include <time.h>

#define MAX_DROPS 32
#define TICK_MS 50               // length of one frame

struct drop {
    int x, y;
    int bad;                     // 1 for X (something to avoid)
    int alive;
};

int main(void)
{
    setlocale(LC_ALL, "");    // so ncurses outputs UTF-8 (the same as Linux)
    initscr();
    cbreak();                    // keys one at a time (do not wait for Enter)
    noecho();                    // do not show typed keys
    keypad(stdscr, TRUE);        // receive arrow keys as KEY_LEFT and so on
    curs_set(0);                 // hide the cursor
    timeout(TICK_MS);            // getch waits up to TICK_MS ms for a key (ERR if none)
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

        if (frame % 6 == 0) {                         // drop a new one now and then
            for (int i = 0; i < MAX_DROPS; i++)
                if (!drops[i].alive) {
                    drops[i] = (struct drop){1 + rand() % (cols - 2), 1, rand() % 4 == 0, 1};
                    break;
                }
        }
        if (frame % 3 == 0) {                         // fall one row every 3 frames
            for (int i = 0; i < MAX_DROPS; i++) {
                struct drop *d = &drops[i];
                if (!d->alive)
                    continue;
                d->y++;
                if (d->y == rows - 1 && abs(d->x - px) <= 1) {   // caught (3 wide)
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

        erase();                                      // redraw (only the differences are sent)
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
