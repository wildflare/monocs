# BASIC reference

[日本語](../../manual/basic-reference.md) | English

Every statement and function of `basic`, with its form, an explanation and an example. How to start and how to edit lines is in [BASIC](basic.md). This page is a translation; if it differs from the Japanese version, the Japanese one is newer.

- In the forms, `[ ]` marks a part you can leave out and `…` a part you can repeat.
- The box under an example is what that example really printed (after `? `, what was typed on the keyboard).
- The numbers and meanings of the errors are in the [list of errors](#list-of-errors).

## Index

<!-- index -->
[ABS](#abs-sgn) [AND](#not-and-or-xor-eqv-imp) [AS](#open-as) [ASC](#asc-chr) [ATN](#sin-cos-tan-atn) [AUTO](#auto) [BEEP](#beep) [CDBL](#cint-csng-cdbl) [CHDIR](#kill-name-chdir) [CHR$](#asc-chr) [CINT](#cint-csng-cdbl) [CIRCLE](#circle) [CLEAR](#clear) [CLOSE](#close) [CLS](#cls) [COLOR](#color) [CONSOLE](#width-console) [CONT](#cont) [COS](#sin-cos-tan-atn) [CSNG](#cint-csng-cdbl) [CSRLIN](#pos-csrlin) [DATA](#data-read-restore) [DATE$](#time-date-timer) [DEF](#def) [DEFDBL](#defint-defsng-defdbl-defstr) [DEFINT](#defint-defsng-defdbl-defstr) [DEFSNG](#defint-defsng-defdbl-defstr) [DEFSTR](#defint-defsng-defdbl-defstr) [DELETE](#delete) [DIM](#dim) [EDIT](#edit) [ELSE](#if-then-else) [END](#end-stop) [EOF](#eof-lof) [EQV](#not-and-or-xor-eqv-imp) [ERASE](#erase) [ERL](#error-err-erl) [ERR](#error-err-erl) [ERROR](#error-err-erl) [EXIT](#system-exit-quit) [EXP](#sqr-exp-log) [FILES](#files-1) [FIX](#int-fix) [FOR](#for-to-step-next) [FRE](#fre) [GET](#get-put) [GHEIGHT](#gwidth-gheight) [GOSUB](#gosub-return) [GOTO](#goto) [GPIO](#gpio) [GWIDTH](#gwidth-gheight) [HEX$](#hex-oct) [IF](#if-then-else) [IMP](#not-and-or-xor-eqv-imp) [INKEY$](#inkey) [INPUT](#input-1) [INPUT$](#input-2) [INSTR](#instr) [INT](#int-fix) [KEY](#key) [KILL](#kill-name-chdir) [LEFT$](#left-right-mid) [LEN](#len) [LET](#let) [LINE](#line) [LIST](#list) [LOAD](#save-load-merge) [LOCATE](#locate) [LOF](#eof-lof) [LOG](#sqr-exp-log) [MERGE](#save-load-merge) [MID$](#left-right-mid) [MOD](#mod) [MOUSE](#mouse) [NAME](#kill-name-chdir) [NEW](#new) [NEXT](#for-to-step-next) [NOT](#not-and-or-xor-eqv-imp) [OCT$](#hex-oct) [ON](#on) [OPEN](#open-as) [OPTION](#option) [OR](#not-and-or-xor-eqv-imp) [PAINT](#paint) [PLAY](#play) [POINT](#point) [POS](#pos-csrlin) [PRESET](#pset-preset) [PRINT](#print) [PSET](#pset-preset) [PUT](#get-put) [QUIT](#system-exit-quit) [RANDOMIZE](#rnd-randomize) [READ](#data-read-restore) [REM](#rem) [RENUM](#renum) [RESTORE](#data-read-restore) [RESUME](#resume) [RETURN](#gosub-return) [RIGHT$](#left-right-mid) [RND](#rnd-randomize) [RUN](#run) [SAVE](#save-load-merge) [SCREEN](#screen) [SGN](#abs-sgn) [SHELL](#shell) [SIN](#sin-cos-tan-atn) [SLEEP](#sleep) [SPACE$](#string-space) [SPC](#tab-spc) [SQR](#sqr-exp-log) [STEP](#for-to-step-next) [STOP](#end-stop) [STR$](#str-val) [STRING$](#string-space) [SWAP](#swap) [SYSTEM](#system-exit-quit) [TAB](#tab-spc) [TAN](#sin-cos-tan-atn) [THEN](#if-then-else) [TIME$](#time-date-timer) [TIMER](#time-date-timer) [TO](#for-to-step-next) [TROFF](#tron-troff) [TRON](#tron-troff) [USING](#using) [VAL](#str-val) [WEND](#while-wend) [WHILE](#while-wend) [WIDTH](#width-console) [WRITE](#write) [XOR](#not-and-or-xor-eqv-imp)
<!-- /index -->

## Basics

### Lines and statements

- Lines with a number (0 to 65529) become the program and run in order of their numbers. A line without a number runs at once.
- Adding, changing or deleting a line clears the variables.
- Put `:` between statements on the same line.
- Upper and lower case are the same. `LIST` shows upper case (text in quotes and comments stay as typed).
- Put spaces between words. `FORI=1` assigns to a variable called `FORI`. Only a line number after `GOTO`, `GOSUB`, `THEN` or `ELSE` can follow directly, as in `GOTO100`.
- `?` is short for `PRINT`, and `'` for `REM`.

### Variables and types

| Mark | Type | Range | Shown with |
|---|---|---|---|
| `%` | integer | -32768 to 32767 | |
| `!` or none | single precision | about ±3.4E+38 | 6 digits |
| `#` | double precision | about ±1.8D+308 | 16 digits |
| `$` | string | no fixed length | |

- A name starts with a letter and continues with letters, digits and `.`. The first 40 characters count. A name cannot be a keyword or start with `FN` (that is a [DEF FN](#def) function), but it may contain a keyword, as `TOTAL` does.
- `A%`, `A`, `A#`, `A$` and the array element `A(1)` are all different variables.
- A variable that was never set is 0, or an empty string.
- [DEFINT](#defint-defsng-defdbl-defstr) and its relatives change the type of variables without a mark.
- A fraction stored in an integer variable is rounded (0.5 goes up). Outside the range you get `Overflow`.

```basic
10 A%=2.6:B=1/3:C#=1/3#:D$="日本語"
20 PRINT A%;B;C#;D$
30 PRINT 1000000;.00001;-2.5
```

```text
 3  .333333  .3333333333333333 日本語
 1E+06  .00001 -2.5
```

### Writing numbers and strings

| Form | Meaning |
|---|---|
| `123`, `-5`, `1.5`, `1.5E-3` | ordinary numbers: integer if it fits, single precision for fractions and larger numbers, double precision from 8 digits |
| `1.5D-3`, `1#` | double precision |
| `&HFF`, `&O17` | hexadecimal, octal. From `&H8000` up the value is negative |
| `"text"` | a quote cannot be written inside; use `CHR$(34)` |

```basic
10 PRINT &HFF;&O17;&HFFFF;1.5E-3;12345678
20 PRINT CHR$(34);"QUOTE";CHR$(34)
```

```text
 255  15 -1  .0015  12345678
"QUOTE"
```

### Operators

From the strongest. Operators of the same strength work from left to right.

| Operator | Meaning |
|---|---|
| `( )`, functions | |
| `^` | power |
| `-` (sign) | `-2^2` is -4 |
| `*` `/` | multiply, divide. The result of `/` can have a fraction |
| `\` | integer division: both sides are rounded to integers, and the fraction of the result is dropped. `¥` is the same |
| `MOD` | remainder of an integer division, with the sign of the left side |
| `+` `-` | add, subtract. `+` also joins strings |
| `=` `<>` `<` `>` `<=` `>=` | compare: -1 if true, 0 if not. Strings compare by character code |
| `NOT`, `AND`, `OR`, `XOR`, `EQV`, `IMP` | [bitwise operators](#not-and-or-xor-eqv-imp), weaker in this order |

- Numbers of different types are calculated in the wider type. When `+ - *` of two integers leaves the integer range, the result is single precision.
- Dividing by 0 gives `Division by zero`.

```basic
10 PRINT 7/2;7\2;7 MOD 3;-7 MOD 3;2^10;-2^2
20 PRINT 5>3;5<3;"ABC"<"ABD";"AB"+"CD"
30 PRINT 200*200;32767+1
```

```text
 3.5  3  1 -1  1024 -4
-1  0 -1 ABCD
 40000  32768
```

### NOT, AND, OR, XOR, EQV, IMP

Both sides are rounded to integers and combined bit by bit. They also join conditions (true is -1, all bits set).

```basic
10 PRINT 6 AND 3;6 OR 3;6 XOR 3;NOT 0;1 EQV 0;1 IMP 0
20 X=5:IF X>1 AND X<10 THEN PRINT "IN RANGE"
```

```text
 2  7  5 -1 -2 -2
IN RANGE
```

### MOD

The remainder of an integer division (see [Operators](#operators)).

## Variables and arrays

### LET

`[LET] variable=expression`: stores a value in a variable. `LET` can be left out.

```basic
10 LET A=1:B=A+1:PRINT A;B
```

```text
 1  2
```

### DIM

`DIM variable(upper[,upper]…)[,variable(…)]…`: makes an array.

- Subscripts go from 0 to the upper bound ([OPTION BASE](#option) can make them start at 1). There can be up to 8 dimensions, upper bounds up to 32767, and about 67 million elements in all.
- An array used without `DIM` gets the upper bound 10. A second `DIM` of the same array gives `Duplicate Definition`.

```basic
10 DIM A(2,3),N$(5)
20 A(2,3)=7:N$(5)="X"
30 PRINT A(2,3);A(0,0);N$(5);B(10)
```

```text
 7  0 X 0
```

### ERASE

`ERASE array[,array]…`: removes arrays (written without parentheses), so that they can be made again with another size.

```basic
10 DIM A(5):A(1)=9
20 ERASE A:DIM A(100):PRINT A(1)
```

```text
 0
```

### OPTION

`OPTION BASE 0` or `OPTION BASE 1`: sets the first subscript of the arrays made after it.

```basic
10 OPTION BASE 1:DIM A(3)
20 A(0)=1
```

```text
Subscript out of range in 20
```

### SWAP

`SWAP variable,variable`: exchanges two variables. Different types give `Type mismatch`.

```basic
10 A=1:B=2:SWAP A,B:PRINT A;B
```

```text
 2  1
```

### DEFINT, DEFSNG, DEFDBL, DEFSTR

`DEFINT letter[-letter][,letter[-letter]]…`: makes variables without a mark that start with these letters integer, single precision, double precision or string. Write it at the top of the program.

```basic
10 DEFINT I-N:DEFSTR S
20 I=2.6:S="ABC":X=2.6
30 PRINT I;S;X
```

```text
 3 ABC 2.6
```

### DEF

`DEF FNname[(variable[,variable]…)]=expression`: makes your own function. The variables in parentheses (up to 8) hold the values passed in while the function is calculated, and then get their old values back. It works only inside a program.

```basic
10 DEF FNA(X,Y)=X*X+Y*Y
20 DEF FNB$(S$)="<"+S$+">"
30 X=100:PRINT FNA(3,4);FNB$("HI");X
```

```text
 25 <HI> 100
```

### CLEAR

`CLEAR`: removes variables, arrays, your own functions and the effect of `DEFINT` and its relatives, and closes open files. Numbers after it are read and ignored.

```basic
10 A=5:CLEAR:PRINT A
```

```text
 0
```

## Output and the screen

### PRINT

`PRINT [expression][; or ,][expression]…`: writes to the screen. `?` does the same.

- `;` continues right after the last value, and `,` at the next position, 14 columns apart. A `;` or `,` at the end keeps the cursor on the line.
- A number has a place for its sign in front (a space if positive) and one space after it.
- Numbers with too many digits look like `1E+06` (double precision: `1D+16`).
- [USING](#using) sets the format, and [TAB, SPC](#tab-spc) the position. `PRINT #number,` writes to a file (see [OPEN](#open-as)).

```basic
10 PRINT "A";1;-2;"B"
20 PRINT "A","B","C"
30 PRINT 1,2;
40 PRINT "NEXT"
```

```text
A 1 -2 B
A             B             C
 1             2 NEXT
```

### USING

`PRINT USING format;expression[;expression]…`: writes values following the format string. If there are more values than places, the format starts again from the beginning.

| Symbol | Meaning |
|---|---|
| `#` | one digit; numbers are aligned to the right |
| `.` | decimal point; the value is rounded to the digits after it |
| `,` | between `#`, puts a `,` every three digits |
| `+` | before or after: always shows the sign |
| `-` | after: shows `-` behind negative numbers only |
| `**` | fills the space in front with `*` |
| `\\` (two `\`), `$$` | puts `¥` or `$` right before the number. `**\` does this and `**` |
| `^^^^` | exponent form |
| `!` | the first character of a string |
| `&  &` | as many characters as the spaces and both `&` together, filled with spaces |
| `@` | the whole string |
| `_` | writes the next character as it is |

A number that does not fit gets a `%` in front.

```basic
10 PRINT USING "###.##";3.14159;22.5
20 PRINT USING "#,###,###";1234567
30 PRINT USING "\\#,###";1980
40 PRINT USING "**###";42
50 PRINT USING "+##  ##-";5;-7
60 PRINT USING "##.##^^^^";12345
70 PRINT USING "[!] [&  &] [@]";"ABC";"ABCDEF";"ABCDEF"
80 PRINT USING "##";123
90 PRINT USING "X=## _#";1;2
```

```text
  3.14 22.50
1,234,567
 ¥1,980
***42
 +5   7-
 1.23E+04
[A] [ABCD] [ABCDEF]
%123
X= 1 #X= 2 #
```

### TAB, SPC

`TAB(column)`, `SPC(count)`: inside `PRINT`, moves to that column (the left edge is 0), or writes that many spaces. If the line is already past the `TAB` column, it moves to that column on the next line.

```basic
10 PRINT "NAME";TAB(10);"AGE"
20 PRINT "TARO";TAB(10);20
30 PRINT "A";SPC(3);"B"
```

```text
NAME      AGE
TARO       20
A   B
```

### WRITE

`WRITE [#number,]expression[,expression]…`: writes the values separated by `,` with strings in quotes. What it writes to a file can be read back with `INPUT #`.

```basic
10 WRITE "A,B",5,-1.5
```

```text
"A,B",5,-1.5
```

### CLS

`CLS [1, 2 or 3]`: clears the text (1, or nothing), the graphics (2) or both (3).

### LOCATE

`LOCATE [column][,[row][,cursor]]`: sets where text goes next. Column and row start at 0, so the top left is `LOCATE 0,0`. Cursor 0 hides the cursor and 1 shows it.

<!-- run only -->
```basic
10 CLS:LOCATE 10,5:PRINT "HERE"
```

### COLOR

`COLOR [text][,[background][,[border][,graphics]]]`: sets the colors. The border color is not used. The graphics color is the one `PSET` and the others use when you give no color.

`COLOR=(number,color)`: changes the color shown for everything drawn with that number, even after drawing.

The colors are 0 black, 1 blue, 2 red, 3 magenta, 4 green, 5 cyan, 6 yellow, 7 white (for text, 7 is the terminal's normal color).

<!-- run only -->
```basic
10 FOR I=1 TO 7:COLOR I:PRINT "COLOR";I:NEXT
```

### POS, CSRLIN

`POS(0)`, `CSRLIN`: the column and row where text goes next (both from 0). The number given to `POS` is not used.

```basic
10 PRINT "ABC";:X=POS(0):PRINT:PRINT X
```

```text
ABC
 3
```

### BEEP

`BEEP`: sounds the terminal's bell.

### PLAY

`PLAY tune[,tune…]`: plays a tune written as a string. The sound comes from the terminal you are connected with (Windows Terminal and postty; other terminals may stay silent).

| Written as | Meaning |
|---|---|
| `C` `D` `E` `F` `G` `A` `B` | The notes. `#` or `+` after a note raises it a semitone, `-` lowers it |
| `C8`, `C4.` | The number is the length (4 is a quarter note; 1 to 64), `.` makes it dotted |
| `R` | A rest, with a length like a note |
| `O4`, `>`, `<` | The octave (0 to 8), one up, one down |
| `L8` | The length of notes without a number |
| `T120` | The tempo: quarter notes per minute (32 to 255) |
| `V8` | The volume (0 to 15) |
| `C4&C8` | Joins notes of the same pitch |

- It starts at `O4 L4 T120 V8`. Changes carry over to the next `PLAY`; `RUN` resets them.
- The next statement runs shortly before the tune ends. Ctrl-C stops it.
- Terminals have two octaves, so `O4` and `O5` sound one octave higher. Notes outside them sound in the nearest octave.
- Lengths are in steps of 1/32 second, so short notes in a fast tune are slightly off.
- Terminals play one note at a time, so second and later tunes are only checked. `@`, `S`, `M` and `Q` (tone and so on) are ignored.

<!-- run only -->
```basic
10 PLAY "T140L4 CCGGAAG2 FFEEDDC2"
```

### WIDTH, CONSOLE

These mean nothing on a terminal, so they and their numbers are read and ignored. This lets existing programs run unchanged.

## Input

### INPUT

`INPUT ["text"; or ,]variable[,variable]…`: reads values from the keyboard.

- After the text, `;` adds `? ` and `,` does not.
- Type several values separated by `,`. Put a string in quotes if it contains `,` or spaces at the ends.
- If the count is wrong or something is not a number, `?Redo from start` appears and the question starts again.

`INPUT #number,variable[,variable]…`: reads from a file (see [OPEN](#open-as)).

<!-- input: TARO,abc -->
<!-- input: TARO,20 -->
```basic
10 INPUT "NAME,AGE";N$,A
20 PRINT "HELLO ";N$;A+1
```

```text
NAME,AGE? TARO,abc
?Redo from start
NAME,AGE? TARO,20
HELLO TARO 21
```

### LINE INPUT

`LINE INPUT ["text";]string variable`: reads a whole line as it is, including `,` and quotes. It adds no `? `. `LINE INPUT #number,variable` reads one line from a file.

<!-- input: a, "b", c -->
```basic
10 LINE INPUT "TEXT> ";L$
20 PRINT "[";L$;"]"
```

```text
TEXT> a, "b", c
[a, "b", c]
```

### INKEY$

`INKEY$`: one character for a key already pressed, or an empty string. It does not wait. The arrow keys are the characters 28 (right), 29 (left), 30 (up) and 31 (down).

<!-- no run -->
```basic
10 K$=INKEY$:IF K$="" THEN 10
20 PRINT "KEY";ASC(K$)
30 IF K$<>"q" THEN 10
```

### KEY

`KEY(number)`: -1 while that key is held down, 0 otherwise. Use it for games that move something while a key is held.

- The number is the character `INKEY$` gives: arrows are 28 right, 29 left, 30 up, 31 down; space is 32; letters are `ASC("A")` and so on (upper and lower case are the same). Several keys can be held at once.
- A key pressed and released since the last check still gives -1 once.
- **It does not work in terminals where `KEY(0)` is 0** (it is always 0 there), because terminals normally do not report key releases. Windows Terminal and postty do.
- `INKEY$` can be used together with it.

<!-- run only -->
```basic
10 X=10:IF KEY(0)=0 THEN PRINT "KEY は使えない端末です":END
20 X=X+KEY(29)-KEY(28):LOCATE X,5:PRINT " * ";
30 IF INKEY$<>"q" THEN SLEEP .03:GOTO 20
```

### MOUSE

`MOUSE(number)`: where the mouse is now, and its buttons.

| Number | Value |
|---|---|
| 0, 1 | The horizontal and vertical position, in the same dots as the drawing statements (for the character position, divide by 8 across and 16 down, or 8 down in `SCREEN` 0 and 1). -1 until the mouse has moved |
| 2, 3 | The left and right button: -1 while held down, 0 otherwise |

- A button that was pressed and already released since the last check also gives -1 once.
- In terminals that do not report the mouse (such as serial ones), the position is always -1. While it is in use, hold Shift and drag to select text in the terminal.

<!-- no run -->
```basic
10 CLS 3:PRINT "ドラッグで線。q で終わり"
20 X=MOUSE(0):Y=MOUSE(1)
30 IF MOUSE(2) AND X>=0 AND PX>=0 THEN LINE (PX,PY)-(X,Y),6
40 PX=X:PY=Y:IF INKEY$<>"q" THEN SLEEP .01:GOTO 20
```

### INPUT$

`INPUT$(count[,#number])`: waits for that many characters and returns them. They are not shown on the screen. With a number, it reads from a file.

## Flow

### GOTO

`GOTO line`: goes to that line.

### IF, THEN, ELSE

`IF condition THEN statements or line [ELSE statements or line]`, `IF condition GOTO line [ELSE …]`: runs the `THEN` side if the condition is not 0, and the `ELSE` side if it is.

- Either side can have several statements joined with `:`. All of it goes on one line.
- An `ELSE` belongs to the nearest `IF`.

```basic
10 FOR X=1 TO 3
20 IF X=1 THEN PRINT "ONE" ELSE IF X=2 THEN PRINT "TWO" ELSE PRINT "MANY"
30 NEXT
40 IF X>3 THEN 60
50 PRINT "SKIPPED"
60 PRINT "END"
```

```text
ONE
TWO
MANY
END
```

### FOR, TO, STEP, NEXT

`FOR variable=start TO end [STEP increment]` … `NEXT [variable[,variable]…]`

- Repeats while increasing the variable until it passes the end. Without `STEP` it goes up by 1.
- If the start is already past the end, the loop does not run at all.
- Afterwards the variable holds the first value past the end.
- `NEXT J,I` is the same as `NEXT J:NEXT I`.
- Loops can be nested 256 deep.

```basic
10 FOR I=1 TO 3:PRINT I;:NEXT:PRINT "/";I
20 FOR I=10 TO 0 STEP -5:PRINT I;:NEXT:PRINT
30 FOR I=1 TO 2:FOR J=1 TO 2:PRINT I;J;",";:NEXT J,I:PRINT
40 FOR I=5 TO 1:PRINT "NEVER":NEXT
```

```text
 1  2  3 / 4
 10  5  0
 1  1 , 1  2 , 2  1 , 2  2 ,
```

### WHILE, WEND

`WHILE condition` … `WEND`: repeats while the condition is not 0.

```basic
10 A=1:WHILE A<100:A=A*2:WEND:PRINT A
```

```text
 128
```

### GOSUB, RETURN

`GOSUB line`, `RETURN [line]`: goes to that line, and `RETURN` comes back to the statement after the `GOSUB`. `RETURN line` goes to that line instead. Calls can be 10,000 deep.

```basic
10 N=3:GOSUB 100:PRINT N
20 N=4:GOSUB 100:PRINT N
30 END
100 N=N*N:RETURN
```

```text
 9
 16
```

### ON

`ON expression GOTO line[,line]…`, `ON expression GOSUB line[,line]…`: goes to the first line for 1, the second for 2, and so on. For 0, or a number past the end of the list, it just continues.

`ON ERROR GOTO line`: goes to that line when an error happens (see [errors](#error-err-erl)).

```basic
10 FOR I=0 TO 3:ON I GOSUB 100,200:NEXT:END
100 PRINT "FIRST":RETURN
200 PRINT "SECOND":RETURN
```

```text
FIRST
SECOND
```

### END, STOP

`END`: closes files and finishes. It is not needed on the last line.

`STOP`: stops with `Break in line`. The variables stay, so you can look at them with `PRINT` and continue with [CONT](#cont).

```basic
10 PRINT "BEFORE":STOP
20 PRINT "AFTER"
```

```text
BEFORE
Break in 10
```

### REM

`REM comment`, `' comment`: skipped to the end of the line.

### SLEEP

`SLEEP seconds`: waits. Fractions work. A Monocs addition.

## Data

### DATA, READ, RESTORE

`DATA value[,value]…`, `READ variable[,variable]…`, `RESTORE [line]`

- `READ` takes the values of the `DATA` in the program, in order, into variables. When they run out you get `Out of DATA`.
- `RESTORE` goes back to the first `DATA`, or to the `DATA` of that line.
- Put a string in quotes if it contains `,` or `:`, or spaces at the ends.

```basic
10 READ N:FOR I=1 TO N:READ A$,P:PRINT A$;P:NEXT
20 RESTORE 40:READ A$:PRINT A$
30 DATA 2
40 DATA APPLE,120," A, B ",300
```

```text
APPLE 120
 A, B  300
APPLE
```

## Handling errors

### ERROR, ERR, ERL

`ON ERROR GOTO line`: from here on, an error goes to that line instead of stopping. `ERR` is the number of the error and `ERL` the line where it happened. `ON ERROR GOTO 0` turns this off; inside the error handling it stops with the message of that error.

`ERROR number`: causes the error with that number (1 to 255). Numbers not in the [list](#list-of-errors) are free for your own use.

### RESUME

Ends the error handling and goes back.

| Form | Goes to |
|---|---|
| `RESUME` | the statement with the error, again |
| `RESUME NEXT` | the statement after it |
| `RESUME line` | that line |

Reaching the end of the program without `RESUME` gives `No RESUME`.

```basic
10 ON ERROR GOTO 100
20 A=0:PRINT 10/A
30 PRINT "A IS";A
40 ERROR 200:PRINT "END":END
100 PRINT "ERR";ERR;"LINE";ERL
110 IF ERR=11 THEN A=5:RESUME
120 RESUME NEXT
```

```text
ERR 11 LINE 20
 2
A IS 5
ERR 200 LINE 40
END
```

## Number functions

Angles are in radians. The functions from `SQR` to `ATN` below give double precision for a double precision number and single precision for the others.

### ABS, SGN

`ABS(number)`, `SGN(number)`: the absolute value, and the sign (1, 0 or -1).

### INT, FIX

`INT(number)`, `FIX(number)`: removes the fraction. `INT` goes down to the next integer, `FIX` toward 0.

```basic
10 PRINT INT(2.5);INT(-2.5);FIX(-2.5);SGN(-3);ABS(-3)
```

```text
 2 -3 -2 -1  3
```

### CINT, CSNG, CDBL

`CINT(number)`, `CSNG(number)`, `CDBL(number)`: converts to integer (rounded), single precision or double precision.

```basic
10 PRINT CINT(2.5);CINT(-2.5);CSNG(1/3#);CDBL(.5)
```

```text
 3 -2  .333333  .5
```

### SQR, EXP, LOG

`SQR(number)`, `EXP(number)`, `LOG(number)`: square root, power of e, natural logarithm. A negative number for `SQR`, or 0 or less for `LOG`, gives `Illegal function call`.

```basic
10 PRINT SQR(2);SQR(2#);EXP(1);LOG(10);LOG(1000)/LOG(10)
```

```text
 1.41421  1.414213562373095  2.71828  2.30259  3
```

### SIN, COS, TAN, ATN

`SIN(angle)`, `COS(angle)`, `TAN(angle)`, `ATN(number)`: trigonometric functions and the arctangent. `ATN(1)*4` makes pi (`ATN(1#)*4` in double precision).

```basic
10 PI#=ATN(1#)*4:PRINT PI#
20 PRINT SIN(PI#/6);COS(PI#/3);TAN(PI#/4)
```

```text
 3.141592653589793
 .4999999999999999  .5000000000000001  .9999999999999999
```

### RND, RANDOMIZE

`RND[(number)]`: a random number from 0 up to but not including 1. A positive number, or none, gives the next one, 0 gives the last one again, and a negative number starts a new sequence from it.

`RANDOMIZE [number]`: starts the sequence that belongs to that number. Without one it uses the time, so the sequence differs each time. If you never use it, the sequence is the same every time `basic` starts.

`INT(RND(1)*6)+1` gives an integer from 1 to 6.

<!-- run only -->
```basic
10 RANDOMIZE:FOR I=1 TO 5:PRINT INT(RND(1)*6)+1;:NEXT:PRINT
```

## String functions

They count characters, and a Japanese character counts as 1.

### LEN

`LEN(string)`: the number of characters.

### LEFT$, RIGHT$, MID$

`LEFT$(string,count)`, `RIGHT$(string,count)`, `MID$(string,position[,count])`: takes characters from the left, the right or the middle. Positions start at 1. Without a count, `MID$` goes to the end.

`MID$(variable,position[,count])=string`: overwrites the middle of a variable. Its length stays the same.

```basic
10 A$="MONOCS BASIC":PRINT LEN(A$);LEFT$(A$,6);"/";RIGHT$(A$,5);"/";MID$(A$,3,2)
20 PRINT LEN("日本語");MID$("日本語",2,1)
30 MID$(A$,8,5)="BIRDS":PRINT A$
```

```text
 12 MONOCS/BASIC/NO
 3 本
MONOCS BIRDS
```

### INSTR

`INSTR([start,]string,wanted)`: the position where it is found (from 1), or 0.

```basic
10 PRINT INSTR("BANANA","NA");INSTR(4,"BANANA","NA");INSTR("BANANA","X")
```

```text
 3  5  0
```

### ASC, CHR$

`ASC(string)`, `CHR$(number)`: the code of the first character, and the character with that code. The codes are Unicode. `ASC` of an empty string gives `Illegal function call`.

```basic
10 PRINT ASC("A");CHR$(66);ASC("あ");CHR$(&H3042)
```

```text
 65 B 12354 あ
```

### STR$, VAL

`STR$(number)`, `VAL(string)`: turns a number into a string as `PRINT` shows it (without the space after it), and the number at the start of a string into a number. If there is none, the result is 0.

```basic
10 PRINT "[";STR$(12);"]";VAL("12.5CM");VAL("&HFF");VAL("ABC")
```

```text
[ 12] 12.5  255  0
```

### HEX$, OCT$

`HEX$(number)`, `OCT$(number)`: a hexadecimal or octal string, for -32768 to 65535.

```basic
10 PRINT HEX$(255);" ";HEX$(-1);" ";OCT$(8);" ";RIGHT$("000"+HEX$(10),4)
```

```text
FF FFFF 10 000A
```

### STRING$, SPACE$

`STRING$(count,character or code)`, `SPACE$(count)`: a string of the same character, or of spaces.

```basic
10 PRINT STRING$(10,"-");STRING$(3,65);"[";SPACE$(3);"]"
```

```text
----------AAA[   ]
```

## Time and the machine

### TIME$, DATE$, TIMER

`TIME$`, `DATE$`, `TIMER`: the time (`12:34:56`), the date (`26/12/24`, year first with two digits) and the seconds since midnight, with a fraction. They cannot set the clock.

<!-- run only -->
```basic
10 T=TIMER:SLEEP .1:PRINT TIME$;" ";DATE$;TIMER-T
```

### GPIO

`GPIO pin,value`: makes the pin an output, at 0 V if the value is 0 and 3.3 V otherwise.

`GPIO(pin)`: makes the pin an input with a pull-up and reads it: 1 with nothing connected, 0 when connected to GND.

Pins use the BCM numbers. A Monocs addition.

<!-- no run -->
```basic
10 IF GPIO(27)=0 THEN GPIO 17,1 ELSE GPIO 17,0
20 SLEEP .01:GOTO 10
```

### FRE

`FRE(0)`: the free memory in bytes. The number in parentheses is not used.

### SHELL

`SHELL ["command"]`: runs a shell command. Without one it opens a shell; `exit` comes back.

```basic
10 SHELL "echo hello"
```

```text
hello
```

## Graphics

The drawing area is 640×200 dots with `SCREEN 0`, 640×400 with `SCREEN 3`, and as large as the terminal window with `SCREEN 4`. The top left is (0,0), and the colors are 0 to 7. Anything outside is not drawn.

Any `(x,y)` can also be written `STEP(dx,dy)`, the distance from the last point. How the picture reaches the terminal is described under ["Graphics" in BASIC](basic.md#graphics).

### SCREEN

`SCREEN number`: 0 or 1 for 640×200 (the default), 2 or 3 for 640×400, 4 for the size of the terminal window. Changing the size clears the graphics. Later arguments are not used.

- `SCREEN 4` counts 8×16 dots per character, so a window of 120 columns by 40 rows gives 960×640 (up to 512 columns by 160 rows). Pictures line up with the columns and rows of `LOCATE` just as in `SCREEN 3`.
- The size is taken when `SCREEN 4` runs. After resizing the window, run `SCREEN 4` again to match it.
- Without a terminal (when the output goes to a file, for example), the window counts as 80 columns by 25 rows.
- N88-BASIC has no `SCREEN 4`.

### GWIDTH, GHEIGHT

`GWIDTH`, `GHEIGHT`: the width and height of the drawing area in dots. The bottom right dot is `(GWIDTH-1,GHEIGHT-1)`. N88-BASIC does not have them. The example draws a circle in the middle, half as high as the drawing area.

```basic
10 PRINT GWIDTH;GHEIGHT
20 SCREEN 3:CLS 3:PRINT GWIDTH;GHEIGHT
30 CIRCLE (GWIDTH/2,GHEIGHT/2),GHEIGHT/4,6
40 PRINT POINT(420,200)
```

```text
 640  200
 640  400
 6
```

### PSET, PRESET

`PSET (x,y)[,color]`, `PRESET (x,y)[,color]`: draws a dot. Without a color, `PSET` uses the graphics color of `COLOR` and `PRESET` the background color.

### LINE

`LINE [(x0,y0)]-(x1,y1)[,[color][,[B or BF][,pattern]]]`: draws a line. `B` makes it a box and `BF` a filled box. Without the first point it starts at the last point. The pattern is 16 dots as bits; `&HF0F0` gives a dashed line.

```basic
10 SCREEN 3:CLS 3
20 LINE (0,0)-(100,50),2:LINE -(200,0),4
30 LINE (10,60)-(90,90),1,B:LINE (110,60)-(190,90),6,BF
40 LINE (0,100)-(200,100),7,,&HF0F0
50 PRINT POINT(0,0);POINT(150,75);POINT(50,75);POINT(700,0)
```

```text
 2  6  0 -1
```

### CIRCLE

`CIRCLE (x,y),radius[,[color][,[start][,[end][,[ratio][,F[,fill color]]]]]]`

- Start and end are angles in radians (0 to 6.2832), counterclockwise from the right. A negative angle also draws the line from the center (a pie slice).
- The ratio is height divided by width. Without it, it is 1 with `SCREEN 3` and 0.5 with `SCREEN 0`, where the dots are tall, so that the circle looks round.
- `F` fills it.

```basic
10 SCREEN 3:CLS 3
20 CIRCLE (100,100),50,2
30 CIRCLE (250,100),50,4,-.5,-2
40 CIRCLE (400,100),50,6,,,.5,F
50 PRINT POINT(150,100);POINT(100,100);POINT(400,100)
```

```text
 2  0  6
```

### PAINT

`PAINT (x,y)[,color][,border color]`: fills from that point until it meets the border color. Without a border color, the fill color is used.

```basic
10 SCREEN 3:CLS 3
20 CIRCLE (100,100),50,2:PAINT (100,100),4,2
30 PRINT POINT(100,100);POINT(200,100)
```

```text
 4  0
```

### GET, PUT

`GET@ (x0,y0)-(x1,y1),array`, `PUT@ (x,y),array[,method]`: copies a rectangle into an array and pastes it elsewhere (the `@` can be left out).

- For an integer array, an upper bound of `((width+7)\8)*height*3/2+2` is enough.
- The method is `PSET` (as it is), `PRESET` (colors inverted), `OR`, `AND` or `XOR` (the default; pasting twice at the same place restores the picture).

```basic
10 SCREEN 3:CLS 3:DIM A%(200)
20 LINE (0,0)-(15,15),2,BF
30 GET@ (0,0)-(15,15),A%
40 PUT@ (100,100),A%,PSET:PRINT POINT(105,105)
50 PUT@ (100,100),A%:PRINT POINT(105,105)
```

```text
 2
 0
```

### POINT

`POINT(x,y)`: the color number of that dot, or -1 outside the screen.

## Files

### OPEN, AS

`OPEN "name" FOR INPUT AS #number`, `… FOR OUTPUT …`, `… FOR APPEND …`: opens a file to read, to write from the start, or to add to the end. Numbers are 1 to 15. `OUTPUT` erases what was in the file.

| Statement or function | Meaning |
|---|---|
| `PRINT #number,…` | writes as on the screen; also `PRINT #number,USING …` |
| `WRITE #number,…` | writes with `,` and quotes |
| `INPUT #number,variable…` | reads values separated by `,` or line ends; numbers also by spaces |
| `LINE INPUT #number,variable` | reads a line as it is |
| `INPUT$(count,#number)` | reads that many characters |

```basic
10 OPEN "test.txt" FOR OUTPUT AS #1
20 WRITE #1,"APPLE",120:WRITE #1,"A, B",300
30 CLOSE #1
40 OPEN "test.txt" FOR INPUT AS #1
50 WHILE NOT EOF(1):INPUT #1,N$,P:PRINT N$;P:WEND
60 CLOSE #1
```

```text
APPLE 120
A, B 300
```

### CLOSE

`CLOSE [#number[,#number]…]`: closes files, or all of them without a number. `END`, `RUN` and `NEW` also close them.

### EOF, LOF

`EOF(number)`, `LOF(number)`: -1 if there is nothing left to read, otherwise 0; and the size of the file in bytes. `EOF` works only for files opened for `INPUT`.

### FILES

`FILES ["folder"]`: lists the files. Folders are shown with `/`.

### KILL, NAME, CHDIR

`KILL "name"`, `NAME "old name" AS "new name"`, `CHDIR "folder"`: deletes a file, renames it, or changes the current folder.

```basic
10 OPEN "a.txt" FOR OUTPUT AS #1:PRINT #1,"HI":CLOSE
20 NAME "a.txt" AS "b.txt"
30 OPEN "b.txt" FOR INPUT AS #1:LINE INPUT #1,A$:PRINT A$;LOF(1):CLOSE
40 KILL "b.txt"
```

```text
HI 3
```

## Working with programs

These are typed at the `Ok` screen. `NEW`, `LOAD`, `MERGE`, `DELETE` and `RENUM` inside a program end it there.

### RUN

`RUN [line]`: clears the variables and runs from the start, or from that line. `RUN "name"` loads a program and runs it.

When you run a program from the shell with `basic FILE.bas`, the exit status is 1 if it stopped with an error and 0 otherwise.

### LIST

`LIST [line][-[line]]`: shows the program. `LIST 100`, `LIST 100-200`, `LIST -200` and `LIST 100-` all work.

### NEW

`NEW`: removes the program and the variables. What you did not save is lost.

### SAVE, LOAD, MERGE

`SAVE "name"`, `LOAD "name"`, `MERGE "name"`: saves the program, loads one, or adds one to the current program (lines with the same number are replaced).

- `.bas` is added if the name has no `.`. An existing file is overwritten without asking.
- The file is plain text, so you can write it with another editor. A line without a number gives `Direct statement in file`.

### AUTO

`AUTO [start][,increment]`: numbers the lines as you type (from 10, by 10, if left out). An empty line or Ctrl-C ends it. A line that already exists is shown so that you can change it.

### EDIT

`EDIT line`: shows the line for you to change. If you change its number, you get a copy and the original stays.

### DELETE

`DELETE line[-[line]]`: deletes lines. Ranges are written as for `LIST`. Typing just a number also deletes that line.

### RENUM

`RENUM [new number][,[old number][,increment]]`: renumbers the lines (all of them, from 10 by 10, if left out). The line numbers after `GOTO`, `GOSUB`, `THEN` and so on change too. A number that points to a missing line is reported as `Undefined line`. Numbers inside expressions, as in `IF ERL=100`, are not changed.

### CONT

`CONT`: continues after Ctrl-C, `STOP` or `END`. After you change the program, or after an error, it gives `Can't continue`.

### TRON, TROFF

`TRON`, `TROFF`: starts and stops showing the number of each line as it runs, like `[10]`.

```basic
10 TRON
20 FOR I=1 TO 2
30 NEXT
40 TROFF
```

```text
[20][30][30][40]
```

### SYSTEM, EXIT, QUIT

`SYSTEM`: leaves BASIC. `EXIT` and `QUIT` do the same (Monocs additions).

## List of errors

When a program stops you see `message in line`.

| Number | Message | Meaning |
|---|---|---|
| 1 | `NEXT without FOR` | no `FOR` for this `NEXT` |
| 2 | `Syntax error` | the statement is written wrongly |
| 3 | `RETURN without GOSUB` | `RETURN` without a `GOSUB` |
| 4 | `Out of DATA` | not enough `DATA` for `READ` |
| 5 | `Illegal function call` | an argument has a wrong value |
| 6 | `Overflow` | a number is outside the range of its type |
| 7 | `Out of memory` | not enough memory, or nested too deep |
| 8 | `Undefined line number` | there is no such line |
| 9 | `Subscript out of range` | a subscript is outside the array, or the number of dimensions is wrong |
| 10 | `Duplicate Definition` | `DIM` of an array that exists |
| 11 | `Division by zero` | divided by 0 |
| 12 | `Illegal direct` | this statement works only in a program |
| 13 | `Type mismatch` | a number where a string belongs, or the reverse |
| 17 | `Can't continue` | `CONT` has nothing to continue |
| 18 | `Undefined user function` | the function has no `DEF FN` |
| 19 | `No RESUME` | the error handling has no `RESUME` |
| 20 | `RESUME without error` | `RESUME` without an error |
| 22 | `Missing operand` | an expression or number is missing |
| 23 | `Line buffer overflow` | the line is too long (does not happen now) |
| 26 | `FOR without NEXT` | no `NEXT` for a `FOR` that is skipped |
| 29 | `WHILE without WEND` | no `WEND` for a `WHILE` that is skipped |
| 30 | `WEND without WHILE` | no `WHILE` for this `WEND` |
| 52 | `Bad file number` | the file number is not 1 to 15 |
| 53 | `File not found` | there is no such file |
| 54 | `File already open` | that number is already open |
| 55 | `Input past end` | read past the end of the file |
| 56 | `Bad file name` | the name is empty |
| 57 | `Direct statement in file` | a loaded file has a line without a number |
| 60 | `File not OPEN` | that number is not open |
| 64 | `Disk I/O error` | reading or writing failed |

Other numbers give `Unprintable error`. The numbers are meant to follow N88-BASIC but have not been compared with the real one.

## Limits

| Item | Limit |
|---|---|
| Line number | 65529 |
| Length of a typed line | 1023 bytes (a Japanese character is 3 bytes) |
| Variable name | 40 characters |
| Arrays | 8 dimensions, upper bound 32767, about 67 million elements in all |
| Nested `FOR`, nested `WHILE` | 256 each |
| Nested `GOSUB` | 10,000 |
| `DEF FN`: arguments, nested calls | 8, 100 |
| Files open at once | 15 |
