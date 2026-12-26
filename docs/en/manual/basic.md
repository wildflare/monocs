# BASIC

[日本語](../../manual/basic.md) | English

`basic` is a BASIC in the style of N88-BASIC. A line typed with a number becomes part of the program; a line without one runs at once.

```
/> basic
Monocs BASIC 0.1
Ok
PRINT 2+3
 5
Ok
10 FOR I=1 TO 3
20 PRINT "HELLO";I
30 NEXT
RUN
HELLO 1
HELLO 2
HELLO 3
Ok
SAVE "HELLO"
Ok
```

- Leave with `SYSTEM` (`EXIT` and `QUIT` work too), or Ctrl-D at the start of a line. Ctrl-C stops a running program and `CONT` continues it.
- The up and down keys bring back earlier lines. `EDIT number` shows a program line so that you can change it in place.
- `basic FILE.bas` runs a program and returns to the shell.
- Every statement and function is explained with an example in the [BASIC reference](basic-reference.md).
- Examples are in `/usr/share/samples/basic` (`graph`, `ball`, `guess`, `stars`, `music`, `block`, `led`, `mandel`).

## Statements

| Kind | Statements |
|---|---|
| Output and input | `PRINT` (`?`), `PRINT USING`, `INPUT`, `LINE INPUT`, `WRITE` |
| Flow | `IF … THEN … ELSE`, `FOR … TO … STEP`, `NEXT`, `WHILE`, `WEND`, `GOTO`, `GOSUB`, `RETURN`, `ON … GOTO`, `ON … GOSUB`, `END`, `STOP` |
| Variables | `LET`, `DIM`, `ERASE`, `OPTION BASE`, `SWAP`, `DEFINT`, `DEFSNG`, `DEFDBL`, `DEFSTR`, `DEF FN`, `CLEAR` |
| Data | `DATA`, `READ`, `RESTORE` |
| Errors | `ON ERROR GOTO`, `RESUME`, `ERROR` |
| Screen | `CLS` (1 text, 2 graphics, 3 both), `LOCATE column,row` (from 0), `COLOR text[,background[,,graphics]]` |
| Sound | `PLAY "CDEFG"` (played by the terminal: Windows Terminal and postty), `BEEP` |
| Graphics | `SCREEN`, `PSET`, `PRESET`, `LINE`, `CIRCLE`, `PAINT`, `GET@`, `PUT@`, `COLOR=(number,color)` |
| Files | `OPEN "name" FOR INPUT (OUTPUT, APPEND) AS #1`, `PRINT #1`, `INPUT #1`, `LINE INPUT #1`, `CLOSE` |
| Program | `LIST`, `RUN`, `NEW`, `SAVE`, `LOAD`, `MERGE`, `DELETE`, `RENUM`, `AUTO`, `EDIT`, `CONT`, `TRON`, `TROFF` |
| Folders | `FILES`, `KILL`, `NAME … AS …`, `CHDIR` |
| Other | `RANDOMIZE`, `REM` (`'`), `SYSTEM` |
| Added by Monocs | `GPIO pin,value` (output), `SLEEP seconds` (fractions work), `SHELL "command"` |

The colors are 0 black, 1 blue, 2 red, 3 magenta, 4 green, 5 cyan, 6 yellow and 7 white (7 is the terminal's normal color).

## Functions

- Numbers: `ABS` `INT` `FIX` `SGN` `SQR` `SIN` `COS` `TAN` `ATN` `EXP` `LOG` `RND` `CINT` `CSNG` `CDBL`
- Strings: `LEN` `LEFT$` `RIGHT$` `MID$` `INSTR` `CHR$` `ASC` `STR$` `VAL` `STRING$` `SPACE$` `HEX$` `OCT$`
- Other: `INKEY$` `INPUT$` `TIME$` `DATE$` `TIMER` `POS` `CSRLIN` `EOF` `LOF` `ERR` `ERL` `FRE` `POINT(x,y)` (the color of a dot) `KEY(n)` (keys held down) `MOUSE(n)` (the mouse) `GPIO(pin)` (an input with a pull-up), and `TAB` and `SPC` inside `PRINT`

Operators, strongest first: `^`, minus sign, `*` `/`, `\` (integer division), `MOD`, `+` `-`, comparisons, `NOT` `AND` `OR` `XOR` `EQV` `IMP`.

## Graphics

```
10 SCREEN 3:CLS 3
20 LINE (100,100)-(300,250),4,BF
30 CIRCLE (400,200),80,6:PAINT (400,200),2,6
```

- `SCREEN 0` is 640×200, `SCREEN 3` is 640×400, and `SCREEN 4` fits the window (`GWIDTH`, `GHEIGHT`).
- On terminals that support Sixel (Windows Terminal 1.22 or later, for example) pictures use real dots, elsewhere braille characters.
- The environment variable `BASIC_GRAPHICS` (`sixel`, `braille`, `none`) selects how pictures appear, and `BASIC_COMPILE` (`0`, `1`) whether programs are turned into machine code.
- For smooth animation, wait with `SLEEP .03` after each frame.

## Number types

| Mark | Type | Range and digits |
|---|---|---|
| `%` | Integer | -32768 to 32767 |
| `!` (or no mark) | Single precision | Shown with 6 digits; 1000000 is shown as `1E+06` |
| `#` | Double precision | Shown with 16 digits |
| `$` | String | No fixed limit on the length |

## Speed

A program that runs for long is turned into machine code on the way. You do not have to do anything. Making loop variables integers, for example with `DEFINT I-N`, makes it faster.

## Differences from N88-BASIC

- `PLAY` plays one note at a time, without chords or tones.
- There is no `POKE`, `USR`, random-access files, `WINDOW` or `VIEW`.
- Change an earlier line with `EDIT`, not on the screen.
- Text is UTF-8. `LEN("日本")` is 2.
- `SCREEN 4`, `GWIDTH` and `GHEIGHT` exist only on Monocs.
