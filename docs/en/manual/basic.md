# BASIC

[日本語](../../manual/basic.md) | English

`basic` is a BASIC in the style of N88-BASIC. A line typed with a number becomes part of the program; a line without one runs at once.

```
/> basic
Monocs BASIC 0.1 (N88-BASIC style)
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
- Examples are in `/usr/share/samples/basic` (graph: pictures, ball: a bouncing ball, guess: a number game, stars: a star field, led: blink an LED, mandel: the Mandelbrot set, bench: speed).

## Statements

| Kind | Statements |
|---|---|
| Output and input | `PRINT` (`?`), `PRINT USING`, `INPUT`, `LINE INPUT`, `WRITE` |
| Flow | `IF … THEN … ELSE`, `FOR … TO … STEP`, `NEXT`, `WHILE`, `WEND`, `GOTO`, `GOSUB`, `RETURN`, `ON … GOTO`, `ON … GOSUB`, `END`, `STOP` |
| Variables | `LET`, `DIM`, `ERASE`, `OPTION BASE`, `SWAP`, `DEFINT`, `DEFSNG`, `DEFDBL`, `DEFSTR`, `DEF FN`, `CLEAR` |
| Data | `DATA`, `READ`, `RESTORE` |
| Errors | `ON ERROR GOTO`, `RESUME`, `ERROR` |
| Screen | `CLS` (1 text, 2 graphics, 3 both), `LOCATE column,row` (from 0), `COLOR text[,background[,,graphics]]`, `BEEP` |
| Graphics | `SCREEN`, `PSET`, `PRESET`, `LINE`, `CIRCLE`, `PAINT`, `GET@`, `PUT@`, `COLOR=(number,color)` (see "Graphics" below) |
| Files | `OPEN "name" FOR INPUT (OUTPUT, APPEND) AS #1`, `PRINT #1`, `INPUT #1`, `LINE INPUT #1`, `CLOSE` |
| Program | `LIST`, `RUN`, `NEW`, `SAVE`, `LOAD`, `MERGE`, `DELETE`, `RENUM`, `AUTO`, `EDIT`, `CONT`, `TRON`, `TROFF` |
| Folders | `FILES`, `KILL`, `NAME … AS …`, `CHDIR` |
| Other | `RANDOMIZE`, `REM` (`'`), `SYSTEM` |
| Added by Monocs | `GPIO pin,value` (output), `SLEEP seconds` (fractions work), `SHELL "command"` |

The colors are 0 black, 1 blue, 2 red, 3 magenta, 4 green, 5 cyan, 6 yellow and 7 white (7 is the terminal's normal color).

## Functions

- Numbers: `ABS` `INT` `FIX` `SGN` `SQR` `SIN` `COS` `TAN` `ATN` `EXP` `LOG` `RND` `CINT` `CSNG` `CDBL`
- Strings: `LEN` `LEFT$` `RIGHT$` `MID$` `INSTR` `CHR$` `ASC` `STR$` `VAL` `STRING$` `SPACE$` `HEX$` `OCT$`
- Other: `INKEY$` `INPUT$` `TIME$` `DATE$` `TIMER` `POS` `CSRLIN` `EOF` `LOF` `ERR` `ERL` `FRE` `POINT(x,y)` (the color of a dot) `GPIO(pin)` (an input with a pull-up), and `TAB` and `SPC` inside `PRINT`

Operators, strongest first: `^`, minus sign, `*` `/`, `\` (integer division), `MOD`, `+` `-`, comparisons, `NOT` `AND` `OR` `XOR` `EQV` `IMP`.

## Graphics

```
10 SCREEN 3:CLS 3
20 LINE (100,100)-(300,250),4,BF
30 CIRCLE (400,200),80,6:PAINT (400,200),2,6
```

| Statement | What it does |
|---|---|
| `SCREEN 0`, `SCREEN 3` | 640×200 (at the start) or 640×400 dots, 8 colors |
| `SCREEN 4` | As large as the terminal window (8×16 dots per character: 960×640 for 120 columns by 40 rows). `GWIDTH` and `GHEIGHT` give the size |
| `PSET (x,y)[,color]`, `PRESET (x,y)` | Draw or clear a dot |
| `LINE (x0,y0)-(x1,y1)[,color][,B or BF][,pattern]` | A line, a box with `B`, a filled box with `BF`. Without the first point it starts from the last one |
| `CIRCLE (x,y),radius[,color][,start][,end][,ratio][,F[,color]]` | A circle, arc or ellipse. Angles are in radians; a negative one also draws the line from the center (a pie slice). `F` fills it |
| `PAINT (x,y)[,color][,border color]` | Fill up to the border color |
| `GET@ (x0,y0)-(x1,y1),array`, `PUT@ (x,y),array[,mode]` | Cut out and paste. The mode is `PSET`, `PRESET`, `OR`, `AND` or `XOR` (the default: pasting twice restores the picture) |

- `STEP(dx,dy)` gives a point relative to the last one. The picture lies over the 80×25 text screen (`SCREEN 0` to `3`) or the whole window (`SCREEN 4`), so `LOCATE` can label it.
- An integer array for `GET@` needs `((width+7)\8)*height*3/2+2` elements.
- If the terminal supports **Sixel**, pictures appear with real dots (Windows Terminal 1.22 or later, for example; `basic` asks the terminal). Otherwise they are drawn with braille characters. Set the environment variable `BASIC_GRAPHICS` to `sixel`, `braille` or `none` to choose.
- The picture is sent at most once every 30 ms, and before `SLEEP`, `INPUT` and other waits. For smooth animation, draw a frame and then `SLEEP .03`.

## Number types

| Mark | Type | Range and digits |
|---|---|---|
| `%` | Integer | -32768 to 32767 |
| `!` (or no mark) | Single precision | Shown with 6 digits; 1000000 is shown as `1E+06` |
| `#` | Double precision | Shown with 16 digits |
| `$` | String | No fixed limit on the length |

Make loop variables integers with `DEFINT I` and the like. Use `#` for large numbers.

## Speed

A program starts in the interpreter. Once it has kept running for a while (about 20,000 statements), `basic` translates it to C, compiles it with slimcc and continues in machine code. There is nothing to do beyond the usual `RUN`, and results and errors are the same as in the interpreter.

- Arithmetic, arrays, `IF`, `FOR`, `GOSUB` and string expressions become faster. Statements such as `PRINT`, `LINE` and `INPUT` are still carried out by the interpreter's own code, so they change little.
- Examples on the Zero 2 W, compile time included: sorting 2,000 numbers takes 0.13 s instead of 3.6 s, and the calculation in `mandel` (without drawing) 0.23 s instead of 5.1 s.
- To gain more, make loop variables and array subscripts integers, for example with `DEFINT I-N`.
- After you edit a line, the program is compiled again the next time it runs.
- Set the environment variable `BASIC_COMPILE` to `0` to always interpret, or to `1` to compile from the start. `BASIC_DUMP=FILE` writes out the generated C.

## Differences from N88-BASIC

- It has not been compared with the real one. Details that could not be confirmed (how many digits a single-precision number shows, the file error numbers) follow memory and similar BASICs.
- There is no sound (`PLAY`), machine code (`POKE`, `USR`), random-access files, `WINDOW`, `VIEW` or graphics pages (the later arguments of `SCREEN`). `CONSOLE` and `WIDTH` are read and ignored.
- Text written over a picture hides the picture in that character cell (the real one shows it between the strokes).
- You cannot move the cursor up the screen to change an earlier line; use `EDIT`.
- `SCREEN 4`, `GWIDTH` and `GHEIGHT` exist only on Monocs, not in the original.
- Text is UTF-8. `LEN("日本")` is 2: a Japanese character counts as one. `ASC` and `CHR$` use Unicode numbers.
- Program files are plain text (you can edit them with any editor). A name without a `.` gets `.bas`.
