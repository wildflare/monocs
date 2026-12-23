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

- Leave with `SYSTEM`, or Ctrl-D at the start of a line. Ctrl-C stops a running program and `CONT` continues it.
- The up and down keys bring back earlier lines. `EDIT number` shows a program line so that you can change it in place.
- `basic FILE.bas` runs a program and returns to the shell.
- Examples are in `/usr/share/samples/basic` (guess: a number game, stars: a star field, led: blink an LED, bench: speed).

## Statements

| Kind | Statements |
|---|---|
| Output and input | `PRINT` (`?`), `PRINT USING`, `INPUT`, `LINE INPUT`, `WRITE` |
| Flow | `IF … THEN … ELSE`, `FOR … TO … STEP`, `NEXT`, `WHILE`, `WEND`, `GOTO`, `GOSUB`, `RETURN`, `ON … GOTO`, `ON … GOSUB`, `END`, `STOP` |
| Variables | `LET`, `DIM`, `ERASE`, `OPTION BASE`, `SWAP`, `DEFINT`, `DEFSNG`, `DEFDBL`, `DEFSTR`, `DEF FN`, `CLEAR` |
| Data | `DATA`, `READ`, `RESTORE` |
| Errors | `ON ERROR GOTO`, `RESUME`, `ERROR` |
| Screen | `CLS`, `LOCATE column,row` (from 0), `COLOR text[,background]`, `BEEP` |
| Files | `OPEN "name" FOR INPUT (OUTPUT, APPEND) AS #1`, `PRINT #1`, `INPUT #1`, `LINE INPUT #1`, `CLOSE` |
| Program | `LIST`, `RUN`, `NEW`, `SAVE`, `LOAD`, `MERGE`, `DELETE`, `RENUM`, `AUTO`, `EDIT`, `CONT`, `TRON`, `TROFF` |
| Folders | `FILES`, `KILL`, `NAME … AS …`, `CHDIR` |
| Other | `RANDOMIZE`, `REM` (`'`), `SYSTEM` |
| Added by Monocs | `GPIO pin,value` (output), `SLEEP seconds` (fractions work), `SHELL "command"` |

The colors are 0 black, 1 blue, 2 red, 3 magenta, 4 green, 5 cyan, 6 yellow and 7 white (7 is the terminal's normal color).

## Functions

- Numbers: `ABS` `INT` `FIX` `SGN` `SQR` `SIN` `COS` `TAN` `ATN` `EXP` `LOG` `RND` `CINT` `CSNG` `CDBL`
- Strings: `LEN` `LEFT$` `RIGHT$` `MID$` `INSTR` `CHR$` `ASC` `STR$` `VAL` `STRING$` `SPACE$` `HEX$` `OCT$`
- Other: `INKEY$` `INPUT$` `TIME$` `DATE$` `TIMER` `POS` `CSRLIN` `EOF` `LOF` `ERR` `ERL` `FRE` `GPIO(pin)` (an input with a pull-up), and `TAB` and `SPC` inside `PRINT`

Operators, strongest first: `^`, minus sign, `*` `/`, `\` (integer division), `MOD`, `+` `-`, comparisons, `NOT` `AND` `OR` `XOR` `EQV` `IMP`.

## Number types

| Mark | Type | Range and digits |
|---|---|---|
| `%` | Integer | -32768 to 32767 |
| `!` (or no mark) | Single precision | Shown with 6 digits; 1000000 is shown as `1E+06` |
| `#` | Double precision | Shown with 16 digits |
| `$` | String | No fixed limit on the length |

Make loop variables integers with `DEFINT I` and the like. Use `#` for large numbers.

## Differences from N88-BASIC

- It has not been compared with the real one. Details that could not be confirmed (how many digits a single-precision number shows, the file error numbers) follow memory and similar BASICs.
- There are no graphics (`LINE`, `CIRCLE`, `PSET`), sound (`PLAY`), machine code (`POKE`, `USR`) or random-access files. `SCREEN`, `CONSOLE` and `WIDTH` are read and ignored.
- You cannot move the cursor up the screen to change an earlier line; use `EDIT`.
- Text is UTF-8. `LEN("日本")` is 2: a Japanese character counts as one. `ASC` and `CHR$` use Unicode numbers.
- Program files are plain text (you can edit them with any editor). A name without a `.` gets `.bas`.
