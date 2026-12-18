# 1. Your first C

[日本語](../../tutorial/01-hello.md) | English

In this chapter you write and run a C program, and learn how to read errors and how to "run it again every time you save".

## 1.1 Running it

`/root/tut/hello.c` prints a greeting and a multiplication table.

```c
#include <stdio.h>

int main(void)
{
    printf("Hello, Monocs!\n");
    for (int i = 1; i <= 9; i++) {
        for (int j = 1; j <= 9; j++)
            printf("%3d", i * j);
        printf("\n");
    }
    return 0;
}
```

Run it with `run`.

```
/root/tut> run hello.c
Hello, Monocs!
  1  2  3  4  5  6  7  8  9
  2  4  6  8 10 12 14 16 18
...
  9 18 27 36 45 54 63 72 81
```

`run` compiles on the spot and runs right away. It does not create an executable file. The compile result is remembered, so from the second time it starts immediately. When you change the source, it is compiled again, only then.

As on Linux, you can also make an executable (used in chapter 11).

```sh
cc -o hello hello.c
./hello
```

## 1.2 Changing it

Open it with `nano hello.c` and make the table 12 × 12 (change `9` to `12` and `%3d` to `%4d`). Save with Ctrl-O, quit with Ctrl-X, and `run hello.c` again.

The return value of `main` becomes the exit status in the shell's `$?`.

```
/root/tut> run hello.c > /dev/null; echo $?
0
```

## 1.3 Reading errors

`oops.c` has one mistake on purpose.

```
/root/tut> run oops.c
oops.c:8:19: error: expected ';' before 'printf'
    8 |         total += i
      |                   ^
      |                   ;
```

- `oops.c:8:19` means "file `oops.c`, line 8, column 19".
- Below it you see that line, a `^` pointing at the mistake, and a suggested fix (here, add a `;`).
- The format is the same as GCC on Linux. If you have used GCC on a PC, you can read it the same way.

Add a `;` after `total += i` and run it again. If it prints `total = 55`, it is fixed.

There are other hints too: a misspelled name (`prinft`) gets a suggestion of a similar name, and a standard function used without its `#include` gets the name of the missing header.

## 1.4 Running again on every save (run -w)

`run -w` compiles and runs the program again every time the file is saved.

```
/root/tut> run -w hello.c
Hello, Monocs!
...
run -w: exited with status 0; waiting for changes (Ctrl-C to quit)
```

It keeps waiting. Using `sshfs` from 0.4, edit `hello.c` in your PC's editor and save, and the new result appears on Monocs's screen right away.

```
run -w: hello.c changed; running hello.c again
```

- If you save while it is running, it is stopped and run again.
- On a compile error, the error is shown and it waits for the next save.
- Editing a `.h` in the same folder also makes it run again.
- Press Ctrl-C to quit.

Write in your PC's editor (with highlighting, completion and the keys you know) and see the result on Monocs immediately. This is the fastest way to use Monocs.

## Summary

- `run FILE.c` compiles and runs on the spot.
- Errors look like `FILE:LINE:COL: error: …`, with a suggested fix.
- `run -w FILE.c` runs the program again every time you save.

Next is [2. When it crashes](02-crash.md).
