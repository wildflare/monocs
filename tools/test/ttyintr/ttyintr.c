// 端末の read を待っている間にシグナルが届いたとき（SA_RESTART のあり・なし）の動きを out.txt に書く。
// 画面の「ready N」を見て、run.sh がキーを送る（Linux と Monocs で同じ）
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <termios.h>
#include <unistd.h>

static volatile sig_atomic_t hits;
static FILE *out;
static void on_alarm(int s) { (void)s; hits++; }

static void catch(int flags)
{
    struct sigaction a = {.sa_handler = on_alarm, .sa_flags = flags};
    sigaction(SIGALRM, &a, NULL);
}

static void ready(int n)
{
    printf("ready %d\n", n);
    fflush(stdout);
}

static void do_read(const char *what)
{
    char b[64];
    errno = 0;
    ssize_t n = read(0, b, sizeof b);
    int e = errno;
    fprintf(out, "%s: ", what);
    if (n < 0)
        fprintf(out, "-1 %s", e == EINTR ? "EINTR" : strerror(e));
    else
        for (ssize_t i = 0; i < n; i++)
            fprintf(out, b[i] < 32 ? "\\%d" : "%c", b[i]);
    fprintf(out, ", hits %d\n", (int)hits);
    fflush(out);
}

int main(void)
{
    out = fopen("out.txt", "w");
    // 1 行ずつ: 打ちかけ（ab）でシグナル → EINTR、続き（c Enter）で行の全部が読める
    catch(0);
    alarm(2);
    ready(1);
    do_read("line, no restart");
    ready(2);
    do_read("line, rest");
    // SA_RESTART なら読み続ける
    catch(SA_RESTART);
    alarm(1);
    do_read("line, restart");
    // stdio
    catch(0);
    alarm(2);
    ready(4);
    errno = 0;
    int c = getchar();
    fprintf(out, "getchar: %d, errno %s, ferror %d, feof %d\n", c, errno == EINTR ? "EINTR" : "?", !!ferror(stdin), !!feof(stdin));
    clearerr(stdin);
    ready(5);
    c = getchar();
    fprintf(out, "getchar: %c\n", c);
    while (c != '\n' && c != EOF)
        c = getchar();
    // 1 文字ずつ
    struct termios t, old;
    tcgetattr(0, &old);
    t = old;
    t.c_lflag &= ~(tcflag_t)(ICANON | ECHO);
    tcsetattr(0, TCSANOW, &t);
    alarm(1);
    do_read("raw, no restart");
    t.c_cc[VMIN] = 0;
    t.c_cc[VTIME] = 30;
    tcsetattr(0, TCSANOW, &t);
    alarm(1);
    do_read("raw, VTIME");
    tcsetattr(0, TCSANOW, &old);
    fclose(out);
    printf("tty%s\n", "intr-done");
    return 0;
}
