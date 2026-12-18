# 2. When it crashes

[日本語](../../tutorial/02-crash.md) | English

Programs often go wrong. In this chapter you learn how to see where and what happened, both for programs that crash and for programs that never end.

On Monocs, a crashing program does not stop the OS. The place where it crashed is shown and you are back at the shell.

## 2.1 Seeing the line where it crashed

`crash.c` adds up the prices of the items in a shop and then tries to print the price of "cheese".

```c
struct item *found = NULL;
for (int i = 0; i < 3; i++)
    if (strcmp(shop[i].name, "cheese") == 0)
        found = &shop[i];
printf("cheese costs %d\n", found->price);   // found stays NULL if it is not found
```

The shop does not sell cheese, so `found` stays NULL. Reading what a NULL pointer points to makes the program crash.

```
/root/tut> run crash.c
total = 550

*** program stopped by exception
  at main+0x164 (crash.c:27)
     27 |     printf("cheese costs %d\n", found->price);   // 見つからないと found は NULL
```

(The comment at the end of the line is shown as written in the sample file, in Japanese: "found is NULL if it is not found".)

- `at main+0x164 (crash.c:27)` means "it stopped in the function `main`, at line 27 of `crash.c`".
- That line is shown below it.
- The exit status (`$?`) is 139 (the same value as when a program crashes on Linux).

If it crashed in a function called from `main`, a `from` line shows the caller too.

## 2.2 Seeing variable values (run -g)

Knowing the line does not always tell you why it crashed. Run it with `run -g` and the values of the variables at the time of the crash are shown too.

```
/root/tut> run -g crash.c
total = 550

*** program stopped by exception
  at main+0x208 (crash.c:27)
     27 |     printf("cheese costs %d\n", found->price);   // 見つからないと found は NULL
  local variables:
    main: shop = {...} (struct item[3]), found = 0x0 (struct item *), i = 3 (int)
```

You can see `found = 0x0` (NULL). That is the cause. Try fixing it so that it prints "no cheese" when `found` is NULL.

```c
if (found)
    printf("cheese costs %d\n", found->price);
else
    printf("no cheese\n");
```

`run -g` does not optimize, so the program runs a little slower. Use it only while investigating. It also works together with `run -w` from chapter 1, as in `run -w -g crash.c`.

## 2.3 Stopping a program that never ends (Ctrl-C)

`loop.c` is a program that, by mistake, never ends.

```c
for (;;) {               // never ends
    x = step(x);
    n++;
}
```

Run it, wait a moment, and press Ctrl-C.

```
/root/tut> run -g loop.c
^C
  at main+0x50 (loop.c:13)
     13 |         x = step(x);
  local variables:
    main: x = 9098735375942114722 (unsigned long), n = 232974599 (unsigned long)
/root/tut> echo $?
130
```

You see where it stopped and the variables at that moment. `n` tells you how many times it went round before you stopped it (about 200 million in a few seconds). The exit status is 130 (the same value as stopping with Ctrl-C on Linux).

A list of hexadecimal addresses may appear before the `^C` line. It is a clue for people working on the OS; you can normally skip it.

If Ctrl-C does not stop it (when the program handles Ctrl-C itself), Ctrl-\ will.

## 2.4 Investigating while stopped (run -d)

When the values after a crash are not enough, use the debugger with `run -d`. You can stop the program wherever you like and step through it line by line while looking at variables (the commands have the same names as in Linux's gdb).

```
/root/tut> run -d crash.c
mdb: debugging crash.c (14 lines). 'run' starts it, 'help' shows the commands.
(mdb) break total_price
Breakpoint 1 at 0x3e43040: total_price at crash.c:12.
(mdb) run

Breakpoint 1, total_price at crash.c:12
12	    int sum = 0;
(mdb) next
13	    for (int i = 0; i < n; i++)
(mdb) next
14	        sum += items[i].price;
(mdb) next
13	    for (int i = 0; i < n; i++)
(mdb) p sum
$1 = 120
(mdb) p items[1]
$2 = {name = "bread", price = 250}
(mdb) finish
Run till exit from total_price at crash.c:13
main at crash.c:21
21	    printf("total = %d\n", total_price(shop, 3));
(mdb) continue
total = 550

Program received an exception (SIGSEGV).
main at crash.c:27
27	    printf("cheese costs %d\n", found->price);   // 見つからないと found は NULL
The program cannot continue; 'quit' or 'continue' ends it.
(mdb) p found
$3 = 0x0
(mdb) quit

*** program stopped by exception
  at main+0x208 (crash.c:27)
     27 |     printf("cheese costs %d\n", found->price);   // 見つからないと found は NULL
  local variables:
    main: shop = {...} (struct item[3]), found = 0x0 (struct item *), i = 3 (int)
```

(After `quit`, the detailed exception report from 2.1 appears as well.)

- Choose where to stop with `break FUNCTION` or `break LINE`, and start with `run`.
- `next` (n) goes one line forward. `step` (s) goes into called functions. `finish` runs until the current function returns, and `continue` (c) until the next stop. Pressing Enter on an empty line repeats the last `next` or `step`.
- `print` (p) shows values: `p items[1]`, `p p->x`, `p *p`, `p &x` and so on. `info locals` shows all local variables and `bt` the chain of calls.
- When the program crashes, it also stops at the crashing line, so you can inspect values right there.
- Pressing Ctrl-C while it runs stops at the next line (useful for finding where a never-ending program is looping).
- `quit` stops the program and returns to the shell.

Like `run -g`, `run -d` does not optimize, so the program runs a little slower.

## Summary

- A crash does not stop the OS. `at FUNCTION (FILE:LINE)` tells you where.
- With `run -g` you also see variable values when it crashes or is stopped.
- Stop a program that never ends with Ctrl-C (or Ctrl-\ if that does not work).
- With `run -d` you can stop and step line by line while investigating.

From [chapter 3](03-led.md) on, you connect parts to the pins and drive them.
