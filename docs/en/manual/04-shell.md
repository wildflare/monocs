# 4. The shell

[日本語](../../manual/04-shell.md) | English

The syntax is almost the same as bash.

## Keys

| Key | Action |
|---|---|
| Tab | Complete |
| ↑ ↓ | History |
| Ctrl-A, Ctrl-E | Start and end of the line |
| Ctrl-W, Ctrl-U, Ctrl-K | Delete a word, to the start, to the end |
| Ctrl-L | Clear the screen |
| **Ctrl-C** | Stop the application |
| **Ctrl-\\** | Stop an application that ignores Ctrl-C |
| Ctrl-S, Ctrl-Q | Pause and resume the output |
| Ctrl-D (at the start of a line) | End of input. In the shell, closes the connection |

## Syntax

```sh
a ; b      a && b      a || b          # in order, if it succeeded, if it failed
a | b                                  # pipe (b starts after a ends)
> F   >> F   < F   2> F   2>&1   >&2   # redirection
X=1; echo "$X" ${X:-none} $((X + 1)) $(date)
export X=1                             # a variable applications can see
X=1 prog                               # for this command only
ls *.c   {a,b}   {1..5}   ~            # expansion

if [ -f F ]; then …; elif …; else …; fi
for f in *.c; do …; done
while CONDITION; do …; done
case "$x" in a|b) …;; *) …;; esac
name() { echo "$1"; }                  # functions (with local and return)
( … )   { …; }   cat <<END … END
time prog                              # how long it takes
eval "$CMD"                            # run a string as a command
timeout 5 prog                         # stop it after 5 seconds
```

Not available: `&`, `[[ ]]`, arrays, `set -e`, `trap`, `read`.

## Scripts

`sh` alone opens a new shell; `exit` or Ctrl-D at the start of a line takes you back (typing `sh` at the `!` prompt of the file manager fd gives you a shell while fd stays open). `sh FILE ARGS…` runs a script in another shell, `source FILE` in this one. `/root/.profile` runs at boot. The editor mi and fd are in English by default; write `export LANG=ja_JP.UTF-8` there to get them in Japanese.

## How a command is found

Built-in commands come first, then `NAME` or `NAME.c` in `PATH` (`/root/apps:/usr/bin`). `which NAME` tells you.

## Exit status

Success 0, compile error 1, syntax error 2, timeout 124, not found 127, Ctrl-C 130, Ctrl-\\ 131, exception 139.
