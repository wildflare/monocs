# 4. The shell

[日本語](../../manual/04-shell.md) | English

The Monocs shell accepts almost the same syntax as bash (POSIX sh). The prompt is the current folder followed by `> `.

```
/root> ls
apps
/root> cd /usr/share/samples
/usr/share/samples> run hello.c
```

## 4.1 Line editing

| Key | Action |
|---|---|
| ← →, Ctrl-B, Ctrl-F | Move one character |
| Alt-B, Alt-F | Move one word |
| Home, End, Ctrl-A, Ctrl-E | Start or end of the line |
| ↑ ↓, Ctrl-P, Ctrl-N | History (200 lines in `/root/.shell_history`; kept across power-off) |
| Backspace, Delete, Ctrl-D | Delete one character (Ctrl-D at the start of a line closes a telnet or ssh connection) |
| Ctrl-W, Alt-Backspace, Alt-D | Delete one word |
| Ctrl-U, Ctrl-K | Delete to the start or to the end |
| Ctrl-L | Clear the screen |
| Tab | Completion (the first word completes command names, the others file names; case-insensitive. Press twice for a list of candidates) |

- Lines that start with a space are not saved in the history (like bash's ignorespace).
- If you type an unfinished line (in the middle of an `if`, an unclosed quote, or a line ending in `\`, `|` or `&&`), the shell prints `> ` and reads the rest.

## 4.2 Keys while an application runs

| Key | Action |
|---|---|
| Ctrl-C | Stop the application (if it registered `signal(SIGINT, …)`, that function is called instead). Exit status 130 |
| Ctrl-\ | Always stop the application (the way out of applications that take Ctrl-C). Exit status 131 |
| Ctrl-S, Ctrl-Q | Pause and resume scrolling output |
| Ctrl-D (at the start of a line) | End of standard input (EOF) |

curses applications (mi, less and others) receive Ctrl-C as a key, so use Ctrl-\ to stop them.

## 4.3 How commands are found

1. **Built-in commands** (cd, run, svc and others; `help` lists them) come first.
2. Next, the folders in the `PATH` environment variable (by default `/root/apps:/usr/bin`) are searched in order for `NAME` (an executable or a folder) or `NAME.c`.
   When found, it is compiled on the spot and run (from the second time, from the cache).
3. A name containing `/` (`./prog`, `/root/apps/mi`) runs that path.

`which NAME` tells you which one will run.

## 4.4 Syntax

### Joining and redirecting

| Syntax | Meaning |
|---|---|
| `a ; b`, a newline | Run in order |
| `a && b`, `a \|\| b` | Run b if a succeeds or fails |
| `a \| b` | a's output becomes b's input (through a temporary file: b runs after a finishes) |
| `> F`, `>> F`, `< F` | Standard output to a file (overwrite or append), a file as standard input |
| `2> F`, `2>> F`, `2>&1` | The same for standard error |
| `>&2`, `N>&M`, `N>&-` | Send number N (0 to 2; 1 if omitted) where M goes, or close it. Applied in the order written (`> F 2>&1` sends both to F; `2>&1 > F` sends only standard output to F) |
| `> /dev/null` | Discard |
| `<<WORD` … `WORD` | Here-document (`<<-WORD` and `<<'WORD'` too) |
| `! a` | Invert success and failure |
| `time a` | Print the time taken (real, user, sys) |

There is no `&` (running in the background), because only one application runs at a time.

### Quoting and expansion

| Syntax | Meaning |
|---|---|
| `'…'` | As is |
| `"…"` | Expand only `$` inside |
| `\x` | The next character as is |
| `$NAME`, `${NAME}` | A variable |
| `$?` | The exit status of the last command |
| `$1`…`$9`, `${10}`, `$#`, `$@`, `$*`, `$0` | Positional parameters (inside a function or `sh FILE`) |
| `${NAME:-word}`, `:=`, `:+`, `:?` (also without `:`) | Rules for unset or empty values |
| `${#NAME}`, `${NAME#p}`, `##`, `%`, `%%`, `${NAME/a/b}`, `//`, `${NAME:pos:len}` | Length, trimming the front or back, replacement, substrings |
| `$(command)`, `` `command` `` | The output of a command |
| `$((expr))` | Integer arithmetic (`+ - * / %`, comparisons, `&& \|\|`, bit operations, `? :`) |
| `*`, `?`, `[…]` | File names (sorted; left as is if nothing matches) |
| `{a,b}`, `{1..5}`, `{01..10..2}` | Brace expansion |
| `~`, `~/…` | `$HOME` (`/root`) |

Values expanded outside quotes are split into words at spaces (`X="a b"; prog $X` passes 2 arguments, `prog "$X"` passes 1).

### Variables

```sh
NAME=value           # a shell variable (not visible to applications)
export NAME=value    # an environment variable (visible to applications)
NAME=value command   # an environment variable only for that command
unset NAME           # remove
env                  # list the environment variables
env -i A=1 command   # run with a changed environment
```

Default environment variables: `HOME=/root`, `PATH=/root/apps:/usr/bin`, `LANG=C.UTF-8`, `TERM=xterm-256color`, and `TZ` (set by time sync).

### Control structures

```sh
if test -f /etc/services.txt; then echo yes; elif …; then …; else echo no; fi
for f in *.c; do echo "$f"; done
while condition; do …; done      # until too
case "$x" in a|b) echo AB;; *) echo other;; esac
for i in 1 2 3; do [ $i = 2 ] && continue; echo $i; done     # break and continue
{ echo a; echo b; } > out.txt    # redirect a group
( cd /tmp; ls )                   # cd and variables inside do not leak out
hello() { echo "hello $1"; }      # functions (local and return too)
hello world
```

`test` and `[` are the same as in POSIX (`-e -f -d -s -n -z -r -w -x`, `-t 0` for a terminal, `= !=`, `-eq -ne -lt -le -gt -ge`, `-nt -ot`, `! -a -o`).

### Scripts

```sh
sh script.sh args…     # as a separate shell (cd and variables inside do not remain)
source script.sh       # in the current shell (. script.sh too)
sh -c 'command'
```

At start-up, if `/root/.profile` exists, its contents are run (put things like `export PATH=…` there).
The services (`/etc/services.txt`) have already started by then.

The shell is `/usr/bin/sh` (its source is the folder `/usr/bin/sh/`), an ordinary program (since 2026-12-15;
before that it was inside the kernel). `system()`, `popen` and `ssh HOST command` also run through `/usr/bin/sh -c`.
If `/usr/bin/sh` is deleted or broken and cannot run, you get the kernel's rescue shell (prompt `rescue>`).
Only the kernel's commands (`recv`, `reboot` and others) and program paths (`/usr/bin/ls.c /`) work there; fix `/usr/bin/sh`
and then type `exit` to go back.

### Exit status

The same as in Linux shells: success 0, stopped by an exception 139, Ctrl-C 130, Ctrl-\ 131, `timeout` expired 124,
could not compile 1, command not found 127, syntax error 2.

### Not supported

`&`, options such as `set -e`, assignments like `$((i++))`, `<<<`, `[[ … ]]`, arrays, `trap`, and `exec`, `eval`, `read` and `printf` (as built-ins).

## 4.5 Commonly used built-in commands

The full list is in [chapter 13](13-commands.md).

```sh
help [NAME]                  # list of commands (by kind); details for NAME
cd DIR / pwd
history [-c]
which NAME
timeout 5 command            # stop it after 5 s (-s KILL and -k SECONDS too)
dmesg                        # the kernel log
date                         # date and time
uptime                       # time since boot
mem                          # memory and the file cache
clock                        # CPU clock and temperature
sync                         # write pending data to the SD card now
reboot / poweroff            # restart or stop
```
