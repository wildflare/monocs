// sshd の代わりに、端末を付けた行を動かすサービス（QEMU 用。sshd は QEMU の外から届かない）。ttyrun.py と同じ順に打ち、
// 届いた出力を /root/test/tty.out に書く
#include <stdio.h>
#include <string.h>
#include <monocs.h>

typedef struct { const char *cmd; bool tty; const char *wait, *send; int rows, cols; } Step;
static const Step steps[] = {
    {.cmd = "/root/test/ttyprobe", .tty = true, .rows = 31, .cols = 101},
    {.wait = "P: ready line\r\n", .send = "\xe3\x81\x82\xe3\x81\x84\xe3\x81\x86\x7f\x7fx\r"},
    {.wait = "P: ready raw\r\n", .send = "\xe3\x81\x82\x03\x13\r"},
    {.wait = "P: ready size\r\n", .rows = 40, .cols = 120},
    {.wait = "P: ready int\r\n", .send = "junk\x03"},
    {.wait = "P: ready last\r\n", .send = "ok\r"},
    {.cmd = "[ -t 0 ] && [ -t 1 ] && echo P: tty; echo P: start; sleep 30; echo P: not here", .tty = true},
    {.wait = "P: start\r\n", .send = "\x03"},
    {.cmd = "[ -t 0 ] || echo P: in notty; [ -t 1 ] || echo P: out notty", .tty = false},
};
#define NSTEPS ((int)(sizeof steps / sizeof steps[0]))

static char out[16384];
static int n, from, step;
static bool running;

int service_poll(void)
{
    if (!running) {
        if (step == NSTEPS)
            return 0;
        const Step *s = &steps[step];
        if ((s->tty ? monocs_rexec_start_tty(s->cmd, s->rows, s->cols) : monocs_rexec_start(s->cmd)) != 0)
            return 0;
        running = true;
        from = n;
        step++;
        return 1;
    }
    int st = monocs_rexec_status();
    int k = monocs_rexec_read(out + n, (int)sizeof out - 64 - n);
    n += k;
    out[n] = '\0';
    if (step < NSTEPS && steps[step].wait) {
        const Step *s = &steps[step];
        const char *p = strstr(out + from, s->wait);
        if (p) {
            from = (int)(p - out) + (int)strlen(s->wait);
            if (s->rows)
                monocs_rexec_set_size(s->rows, s->cols);
            if (s->send)
                monocs_rexec_write(s->send, (int)strlen(s->send));
            step++;
        }
    }
    if (st >= 0 && k == 0) {
        n += sprintf(out + n, "S: status %d\n", st);
        monocs_rexec_release();
        running = false;
        while (step < NSTEPS && steps[step].wait)
            step++;
        if (step == NSTEPS) {
            FILE *f = fopen("/root/test/tty.out", "w");
            fwrite(out, 1, (size_t)n, f);
            fclose(f);
        }
    }
    return k > 0;
}
