// basic: N88-BASIC 風の BASIC。Monocs に付いてくるアプリ
//
//   basic              Ok の画面。番号を付けて打った行はプログラムになり、付けない行はすぐ動く
//   basic FILE.bas     プログラムを動かして終わる
//
// 使い方は docs/manual/basic.md、中の作りは basic.h の頭。
#include "basic.h"
#include <ctype.h>

// 1 行を受け取る。番号が付いていればプログラムに入れ、なければ動かす
static void handle(const char *s)
{
    s += strspn(s, " \t");
    if (!*s)
        return;
    int code = setjmp(top_jmp);         // 字句にする間・行を足す間の誤り（run_line は自分で受ける）
    if (code) {
        put_text(&screen, err_text(code), strlen(err_text(code)));
        put_newline(&screen);
        return;
    }
    if (!isdigit((unsigned char)*s)) {
        run_line(make_line(-1, s));
        fresh_line();
        return;
    }
    char *end;
    long no = strtol(s, &end, 10);
    if (no > 65529)
        err(E_SYNTAX);
    end += *end == ' ';
    reset_run(true);
    enter_line((int)no, end);
}

int main(int argc, char **argv)
{
    term_init();
    if (argc > 1) {
        if (argv[1][0] == '-') {
            fprintf(stderr, "usage: basic [FILE.bas]\n");
            return 2;
        }
        int code = setjmp(top_jmp);
        if (code) {
            fprintf(stderr, "basic: %s: %s\n", argv[1], err_text(code));
            return 1;
        }
        load_program(argv[1], false);
        bool ok = run_line(make_line(-1, "RUN"));
        term_exit();
        return !ok;
    }
    printf("Monocs BASIC 0.1 (N88-BASIC style)\n");
    static char buf[1024];
    bool ok = true;
    for (;;) {
        if (ok)
            put_text(&screen, "Ok\n", 3);
        int n = read_line("", buf, sizeof(buf), NULL, true);
        if (n == -1)
            break;
        // 番号を付けた行の後は Ok を出さない（N88-BASIC と同じ）
        ok = n > 0 && !isdigit((unsigned char)buf[strspn(buf, " \t")]);
        if (n > 0)
            handle(buf);
    }
    term_exit();
    return 0;
}
