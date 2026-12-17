// system() の戻り値（WIFEXITED・WIFSIGNALED）が Linux（Debian の dash）と同じこと（tools/test/sysret/run.sh）
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/wait.h>

static void show(const char *what, int s)
{
    if (WIFSIGNALED(s))
        printf("%-12s signaled %d\n", what, WTERMSIG(s));
    else
        printf("%-12s exited %d\n", what, WEXITSTATUS(s));
}

int main(int argc, char **argv)
{
    if (argc > 1 && argv[1][0] == 's') {     // 例外で止まる
        volatile int *p = 0;
        *p = 1;
    }
    if (argc > 1 && argv[1][0] == 't')       // SIGTERM の既定の動きで終わる
        raise(SIGTERM);
    if (argc > 1 && argv[1][0] == 'l')       // Ctrl-C を待つ
        for (;;)
            ;
    if (argc > 1 && argv[1][0] == 'i') {     // Ctrl-C で止めた子（man system の例と同じ見方）
        int s = system("./sysret loop");
        show("interrupted", s);
        printf("SIGINT? %s\n", WIFSIGNALED(s) && WTERMSIG(s) == SIGINT ? "yes" : "no");
        return 0;
    }
    show("exit 3", system("exit 3"));
    show("true", system("true"));
    show("segv", system("./sysret segv 2>/dev/null"));
    show("term", system("./sysret term"));
    show("exit 130", system("exit 130"));
    show("missing", system("./no-such-program 2>/dev/null"));
    return 0;
}
