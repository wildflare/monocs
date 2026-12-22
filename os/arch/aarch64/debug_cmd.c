// デバッガーのコマンド: 表示（bt・info・list・print）、ブレークポイント、コマンドの行を受けて分ける

#include <ctype.h>
#include <inttypes.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "exception.h"
#include "uart.h"
#include "../../kernel/kshell.h"
#include "debug_int.h"

struct trap_frame *dbg_cur_f;    // 止まっているときの例外の記録

int dbg_frames(Frame *out, int max)
{
    if (!dbg_cur_f)
        return 0;
    int n = 0;
    uint64_t pc = dbg_cur_f->elr, fp = dbg_cur_f->x[29];
    while (n < max && dbg_in_image(pc)) {
        out[n++] = (Frame){pc, fp};
        uint64_t rec[2];
        if ((fp & 7) || !dbg_mem_read(fp, rec, 16) || rec[0] <= fp)
            break;
        pc = rec[1] - 4;    // 呼んだ命令
        fp = rec[0];
    }
    return n;
}

void dbg_print_where(const char *pre, uint64_t pc, bool exact)
{
    const char *file;
    int line;
    if (exact)
        printf("%s%s", pre, dbg_fn_name(pc));
    else
        printf("%s0x%016" PRIx64 " in %s", pre, pc + 4, dbg_fn_name(pc));
    if (dbg_line_of(pc, &file, &line))
        printf(" at %s:%d", dbg_base_name(file), line);
    printf("\n");
}

static void cmd_print(const char *arg)
{
    if (!*arg) {
        printf("usage: print EXPR\n");
        return;
    }
    dbg_tpool_used = 0;
    Parser p = {arg, nullptr};
    Val v;
    if (!dbg_parse_expr(&p, &v) || (dbg_skip_ws(&p), *p.s && !p.err)) {
        printf("%s\n", p.err ? p.err : "A syntax error in expression.");
        return;
    }
    char buf[4096];
    Out o = {buf, 0, sizeof buf};
    dbg_show(&o, v.t, v.st, v.addr, v.lval ? nullptr : v.imm, 0);
    printf("$%d = %s\n", ++dbg.nvals, buf);
}

static void cmd_info_locals(void)
{
    Frame fr[64];
    int n = dbg_frames(fr, 64);
    if (n == 0) {
        printf("No frame selected.\n");
        return;
    }
    int k = dbg.frame_sel < n ? dbg.frame_sel : n - 1;
    int cnt;
    const char *st;
    const DbgVar *vars = dbg_vars_of(dbg.img, dbg_fn_of(fr[k].pc), &cnt, &st);
    if (!vars || !cnt) {
        printf("No locals.\n");
        return;
    }
    for (int i = 0; i < cnt; i++) {
        char buf[2048];
        Out o = {buf, 0, sizeof buf};
        const char *bar = strchr(vars[i].type, '|');
        dbg_show(&o, bar ? bar + 1 : "x0", st, fr[k].fp + (uint64_t)vars[i].addr, nullptr, 0);
        printf("%s = %s\n", vars[i].name, buf);
    }
}

static void cmd_bt(void)
{
    Frame fr[64];
    int n = dbg_frames(fr, 64);
    if (n == 0) {
        printf("No stack.\n");
        return;
    }
    for (int i = 0; i < n; i++) {
        char pre[16];
        snprintf(pre, sizeof pre, "#%-2d ", i);
        dbg_print_where(pre, fr[i].pc, i == 0);
    }
}

static void show_frame(int k)
{
    Frame fr[64];
    int n = dbg_frames(fr, 64);
    if (k >= n)
        return;
    char pre[16];
    snprintf(pre, sizeof pre, "#%-2d ", k);
    dbg_print_where(pre, fr[k].pc, k == 0);
    const char *file;
    int line;
    if (dbg_line_of(fr[k].pc, &file, &line)) {
        dbg_print_line(file, line);
        dbg.list_file = file;
        dbg.list_line = line;
    }
}

// ---- ブレークポイント ----

// LOC（関数の名前、FILE:LINE、LINE、*番地）の番地
static uint64_t resolve(const char *loc, char *what, size_t cap)
{
    if (*loc == '*') {
        uint64_t a = strtoull(loc + 1, nullptr, 0);
        snprintf(what, cap, "%s", dbg_fn_name(a));
        return dbg_in_image(a) ? a : 0;
    }
    const char *colon = strrchr(loc, ':');
    bool numeric = true;
    for (const char *q = colon ? colon + 1 : loc; *q; q++)
        if (!isdigit((unsigned char)*q))
            numeric = false;
    if (numeric && (colon ? colon[1] : loc[0])) {
        int line = atoi(colon ? colon + 1 : loc);
        char file[256] = "";
        if (colon)
            snprintf(file, sizeof file, "%.*s", (int)(colon - loc), loc);
        else if (dbg.list_file)
            snprintf(file, sizeof file, "%s", dbg.list_file);
        // その行（なければ後ろでいちばん近い行）の、いちばん前の番地
        int best = -1;
        for (int i = 0; i < dbg.nls; i++) {
            if (file[0] && !dbg_same_file(file, dbg.ls[i].file))
                continue;
            if (dbg.ls[i].line < line)
                continue;
            if (best < 0 || dbg.ls[i].line < dbg.ls[best].line ||
                (dbg.ls[i].line == dbg.ls[best].line && dbg.ls[i].addr < dbg.ls[best].addr))
                best = i;
        }
        if (best < 0)
            return 0;
        snprintf(what, cap, "%s at %s:%d", dbg_fn_name(dbg.ls[best].addr), dbg_base_name(dbg.ls[best].file), dbg.ls[best].line);
        return dbg.ls[best].addr;
    }
    void *fa = slimcc_symbol(dbg.img, loc);
    if (!fa || !dbg_in_image((uint64_t)fa))
        return 0;
    uint64_t a = dbg_fn_first_line((uint64_t)fa);
    if (!a)
        a = (uint64_t)fa;
    const char *file;
    int line;
    if (dbg_line_of(a, &file, &line))
        snprintf(what, cap, "%s at %s:%d", loc, dbg_base_name(file), line);
    else
        snprintf(what, cap, "%s", loc);
    return a;
}

static void cmd_break(const char *arg, bool temporary)
{
    char what[128];
    char loc[128];
    if (!*arg) {
        if (!dbg_cur_f) {
            printf("usage: break FUNCTION | FILE:LINE | LINE\n");
            return;
        }
        snprintf(loc, sizeof loc, "*%" PRIu64, dbg_cur_f->elr);
        arg = loc;
    }
    uint64_t a = resolve(arg, what, sizeof what);
    if (!a) {
        printf("Function \"%s\" not defined (or no line there).\n", arg);
        return;
    }
    if (!dbg_grow(&dbg.bps, dbg.nbps, &dbg.capbps, sizeof *dbg.bps))
        return;
    Breakpoint *b = &dbg.bps[dbg.nbps++];
    *b = (Breakpoint){++dbg.next_num, a, "", true, temporary, 0};
    snprintf(b->what, sizeof b->what, "%s", what);
    printf("%s %d at 0x%" PRIx64 ": %s.\n", temporary ? "Temporary breakpoint" : "Breakpoint", b->num, a, what);
}

static void cmd_delete(const char *arg)
{
    if (!*arg) {
        dbg.nbps = 0;
        return;
    }
    int num = atoi(arg);
    for (int i = 0; i < dbg.nbps; i++)
        if (dbg.bps[i].num == num) {
            memmove(&dbg.bps[i], &dbg.bps[i + 1], (size_t)(dbg.nbps - i - 1) * sizeof *dbg.bps);
            dbg.nbps--;
            return;
        }
    printf("No breakpoint number %d.\n", num);
}

static void cmd_enable(const char *arg, bool on)
{
    int num = atoi(arg);
    for (int i = 0; i < dbg.nbps; i++)
        if (!*arg || dbg.bps[i].num == num)
            dbg.bps[i].enabled = on;
}

static void cmd_info_break(void)
{
    if (!dbg.nbps) {
        printf("No breakpoints.\n");
        return;
    }
    printf("Num     Type           Disp Enb Address            What\n");
    for (int i = 0; i < dbg.nbps; i++) {
        Breakpoint *b = &dbg.bps[i];
        printf("%-7d breakpoint     %-4s %-3s 0x%016" PRIx64 " in %s\n", b->num, b->temporary ? "del" : "keep",
               b->enabled ? "y" : "n", b->addr, b->what);
        if (b->hits)
            printf("\tbreakpoint already hit %d time%s\n", b->hits, b->hits == 1 ? "" : "s");
    }
}

static void cmd_list(const char *arg)
{
    if (*arg) {
        char what[128];
        uint64_t a = resolve(arg, what, sizeof what);
        const char *file;
        int line;
        if (a && dbg_line_of(a, &file, &line)) {
            dbg.list_file = file;
            dbg.list_line = line - 5 > 1 ? line - 5 : 1;
        } else {
            printf("No line for \"%s\".\n", arg);
            return;
        }
    } else if (dbg.list_file && dbg.list_line > 0 && strcmp(dbg.last_cmd, "list") && strcmp(dbg.last_cmd, "l")) {
        dbg.list_line = dbg.list_line - 5 > 1 ? dbg.list_line - 5 : 1;
    }
    if (!dbg.list_file || !dbg_load_source(dbg.list_file)) {
        printf("No source file.\n");
        return;
    }
    if (dbg.list_line > dbg_src_nlines) {
        printf("Line number %d out of range; \"%s\" has %d lines.\n", dbg.list_line, dbg.list_file, dbg_src_nlines);
        return;
    }
    for (int i = 0; i < 10 && dbg.list_line <= dbg_src_nlines; i++, dbg.list_line++)
        dbg_print_line(dbg.list_file, dbg.list_line);
}

static int read_command(char *buf, int size)
{
    if (isatty(0)) {
        bool raw = uart_get_raw();
        uart_set_raw(true);     // Ctrl-C はキーとして（行を捨てる）
        int n;
        do
            n = kshell_read_line("(mdb) ", buf, size);
        while (n == KSHELL_CANCEL);
        uart_set_raw(raw);
        return n;
    }
    printf("(mdb) ");
    fflush(stdout);
    if (!fgets(buf, size, stdin)) {
        printf("\n");
        return KSHELL_EOF;
    }
    buf[strcspn(buf, "\n")] = '\0';
    printf("%s\n", buf);
    return (int)strlen(buf);
}

static void help(void)
{
    printf("break LOC (b)        stop at LOC: FUNCTION, FILE:LINE, LINE or *ADDRESS\n"
           "tbreak LOC           stop once at LOC\n"
           "delete [N] (d)       delete breakpoint N (all)\n"
           "disable [N]/enable [N]\n"
           "info break (i b)     list breakpoints\n"
           "run (r)              start the program;  start: run and stop in main\n"
           "continue (c)         run to the next breakpoint\n"
           "next (n)             run to the next line (over calls)\n"
           "step (s)             run to the next line (into calls)\n"
           "finish (fin)         run until the current function returns\n"
           "print EXPR (p)       show a variable: x, *p, p->x, s.a, a[3], &x, $pc, $x0\n"
           "info locals (i lo)   show the local variables\n"
           "backtrace (bt)       show the calls;  up, down, frame N: choose a frame\n"
           "list [LOC] (l)       show the source\n"
           "quit (q)             stop the program and the debugger\n"
           "Ctrl-C while the program runs stops it at the next line. An empty line repeats next, step,\n"
           "continue and list.\n");
}

// 打った行を、コマンドの名前 cmd と残り arg に分ける。空の行は、進める・list なら前と同じコマンド（gdb と同じ）。
// することがなければ false
static bool split_line(const char *line, char cmd[64], char arg[256])
{
    static const char *const again[] = {"next", "n", "step", "s", "continue", "c", "list", "l"};
    const char *s = line + strspn(line, " \t");
    if (!*s) {
        for (size_t i = 0; i < sizeof again / sizeof *again; i++)
            if (!strcmp(dbg.last_cmd, again[i]))
                s = dbg.last_cmd;
        if (s != dbg.last_cmd)
            return false;
    }
    size_t n = strcspn(s, " \t");
    snprintf(cmd, 64, "%.*s", (int)(n < 63 ? n : 63), s);
    snprintf(arg, 256, "%s", s + n + strspn(s + n, " \t"));
    for (size_t al = strlen(arg); al && arg[al - 1] == ' '; al--)
        arg[al - 1] = '\0';
    if (s != dbg.last_cmd)
        snprintf(dbg.last_cmd, sizeof dbg.last_cmd, "%s", cmd);
    return true;
}

static void cmd_info(const char *arg)
{
    if (arg[0] == 'b')
        cmd_info_break();
    else if (!strncmp(arg, "lo", 2))
        cmd_info_locals();
    else if (arg[0] == 'f' || arg[0] == 's')
        cmd_bt();
    else
        printf("usage: info break | info locals\n");
}

// up・down・frame
static void cmd_frame(const char *cmd, const char *arg)
{
    Frame fr[64];
    int nf = dbg_frames(fr, 64);
    int k = dbg.frame_sel;
    int cnt = *arg ? atoi(arg) : 1;
    if (cmd[0] == 'u')
        k += cnt;
    else if (cmd[0] == 'd')
        k -= cnt;
    else if (*arg)
        k = atoi(arg);
    if (k < 0) {
        printf("Bottom (innermost) frame selected; you cannot go down.\n");
    } else if (k >= nf) {
        printf("Initial frame selected; you cannot go up.\n");
    } else {
        dbg.frame_sel = k;
        show_frame(k);
    }
}

static int cmd_continue(void)
{
    dbg.mode = M_CONT;
    dbg.ntemps = 0;
    return R_RUN;
}

// next・step
static int cmd_next(bool step)
{
    Frame fr[64];
    if (dbg_frames(fr, 64) == 0) {
        printf("Cannot find bounds of current function\n");
        return R_STAY;
    }
    dbg.mode = step ? M_STEP : M_NEXT;
    dbg_plan_next(fr[0].pc, fr[0].fp, step);
    return R_RUN;
}

static int cmd_finish(void)
{
    Frame fr[64];
    int nf = dbg_frames(fr, 64);
    int k = dbg.frame_sel < nf ? dbg.frame_sel : 0;
    if (nf < 2 || k + 1 >= nf) {
        printf("\"finish\" not meaningful in the outermost frame.\n");
        return R_STAY;
    }
    printf("Run till exit from ");
    dbg_print_where("", fr[k].pc, k == 0);
    dbg.mode = M_FINISH;
    dbg.ntemps = 0;
    uint64_t rec[2];
    if (dbg_mem_read(fr[k].fp, rec, 16))
        dbg_temp_add(rec[1], K_RET, rec[0]);
    return R_RUN;
}

// コマンドの名前か（names は「help h」のように空白で区切った名前）
static bool is(const char *cmd, const char *names)
{
    size_t n = strlen(cmd);
    for (const char *p = names; *p; p += strspn(p, " ")) {
        size_t len = strcspn(p, " ");
        if (len == n && !memcmp(p, cmd, n))
            return true;
        p += len;
    }
    return false;
}

// まだ動かしていないとき（run -d の始め）のコマンド
static int do_before_run(const char *cmd)
{
    if (is(cmd, "start"))
        cmd_break("main", true);
    if (is(cmd, "start run r continue c")) {
        dbg.mode = M_CONT;
        return R_RUN;
    }
    printf("The program is not being run.\n");
    return R_STAY;
}

// 止まっているときのコマンド
static int do_stopped(const char *cmd, const char *arg)
{
    if (is(cmd, "backtrace bt where"))
        cmd_bt();
    else if (is(cmd, "up down frame f"))
        cmd_frame(cmd, arg);
    else if (is(cmd, "run r start"))
        printf("The program is already running.\n");
    else if (is(cmd, "continue c"))
        return cmd_continue();
    else if (is(cmd, "next n step s"))
        return cmd_next(cmd[0] == 's');
    else if (is(cmd, "finish fin"))
        return cmd_finish();
    else
        printf("Undefined command: \"%s\".  Try \"help\".\n", cmd);
    return R_STAY;
}

// 1 つのコマンド。stopped: プログラムが止まっている（false なら始める前）
static int do_command(const char *line, bool stopped)
{
    char cmd[64], arg[256];
    if (!split_line(line, cmd, arg))
        return R_STAY;
    if (is(cmd, "quit q kill"))
        return R_QUIT;
    if (is(cmd, "help h"))
        help();
    else if (is(cmd, "break b br"))
        cmd_break(arg, false);
    else if (is(cmd, "tbreak"))
        cmd_break(arg, true);
    else if (is(cmd, "delete d"))
        cmd_delete(arg);
    else if (is(cmd, "disable enable"))
        cmd_enable(arg, cmd[0] == 'e');
    else if (is(cmd, "info i"))
        cmd_info(arg);
    else if (is(cmd, "list l"))
        cmd_list(arg);
    else if (is(cmd, "print p output"))
        cmd_print(arg);
    else
        return stopped ? do_stopped(cmd, arg) : do_before_run(cmd);
    return R_STAY;
}

int dbg_repl(bool stopped)
{
    char line[256];
    for (;;) {
        int n = read_command(line, sizeof line);
        if (n == KSHELL_EOF)
            return R_QUIT;
        int r = do_command(line, stopped);
        if (r != R_STAY)
            return r;
    }
}
