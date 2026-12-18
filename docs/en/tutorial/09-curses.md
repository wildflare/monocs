# 9. A program with a screen

[日本語](../../tutorial/09-curses.md) | English

In this chapter you write a program that uses the whole terminal screen: a small game in which you catch falling stars. You learn how to redraw the screen and how to read keys without waiting.

Parts: none.

## 9.1 curses

To write characters anywhere on the terminal and give them colors, you use a library called curses. Monocs's curses is the real ncurses, the same as on Linux, and as on Linux you link it with `-lncursesw` (the first time takes ten-odd seconds to compile ncurses; after that it starts right away).

```
/root/tut> run -lncursesw catch.c
```

```
score 11  lives 2  (left/right to move, q to quit)

              X
                          *
         X
                                    X
                                          *
                     *
                                                          *
                                    \_/
```

Move the catcher (`\_/`) at the bottom with ← and →. Catching a yellow `*` scores 1 point; hitting a red `X` loses a life. The game ends with q or when you run out of lives, and your score is shown.

## 9.2 Starting and ending

```c
initscr();                   // start curses (take over the screen)
cbreak();                    // receive keys one at a time (do not wait for Enter)
noecho();                    // do not show typed keys on the screen
keypad(stdscr, TRUE);        // receive arrow keys as KEY_LEFT and so on
curs_set(0);                 // hide the cursor
timeout(TICK_MS);            // getch waits up to 50 ms for a key
...
endwin();                    // restore the terminal
```

Calling `endwin` brings back the screen from before the game. Even if the program crashes or you stop it with Ctrl-C, Monocs restores the terminal (if you use `raw` instead of `cbreak`, Ctrl-C is passed to the program as a key too; then stop it with Ctrl-\).

## 9.3 Moving one frame at a time

The body of the game is a loop: "read a key → move things → draw".

```c
while (lives > 0) {
    int key = getch();               // wait up to 50 ms for a key; ERR if there is none
    if (key == 'q')
        break;
    if (key == KEY_LEFT && px > 1)
        px--;
    if (key == KEY_RIGHT && px < cols - 2)
        px++;

    (drop the stars, check for catches)

    erase();                         // clear the screen
    mvprintw(0, 0, "score %d  lives %d ...", score, lives);
    for (each star)
        mvaddch(y, x, '*');          // one character at (y, x)
    mvprintw(rows - 1, px - 1, "\\_/");
    refresh();                       // send to the terminal
    frame++;
}
```

- Because of `timeout(50)`, `getch` returns after 50 ms even without a key. The game keeps moving without waiting for keys.
- Even though `erase()` redraws everything each time, `refresh()` sends the terminal only what differs from the previous screen. You do not have to think about how to draw, and little data is sent.
- Coordinates are (row, column), with (0, 0) at the top left. Ask for the screen size with `getmaxyx(stdscr, rows, cols)`.

## 9.4 Colors

```c
start_color();
use_default_colors();                  // -1 means the terminal's normal color
init_pair(1, COLOR_YELLOW, -1);        // pair 1: yellow text on the normal background
...
attron(COLOR_PAIR(1));
mvaddch(y, x, '*');
attroff(COLOR_PAIR(1));
```

## 9.5 Try it

- Make the stars fall faster every 10 points (make the 3 in `frame % 3` smaller).
- Save the best score to a file (`/root/tut/catch.best`) and show it the next time you play.
- Move with two buttons from chapter 4 instead of ← and → (`-lgpio`; check whether they are pressed with `gpio_get`).

## Summary

- Link curses with `-lncursesw`, start with `initscr` and end with `endwin`.
- Use `getch` with a `timeout` to run the loop without waiting for keys.
- Redraw everything each time and `refresh`; only the differences are sent.

Next is [10. Going online](10-network.md).
