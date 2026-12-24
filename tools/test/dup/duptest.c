// dup・dup2・dup3・fcntl(F_DUPFD) の試験（2026-12-11）。Linux（gcc・glibc）と Monocs で同じ出力になること
// （tools/test/dup/run.sh。標準出力はファイルに向けて動かす）
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <unistd.h>

// errno は名前で（strerror の文は C ライブラリごとに違う）
static void show(const char *what, int r)
{
    const char *e = errno == EBADF ? "EBADF" : errno == EINVAL ? "EINVAL" : errno == EMFILE ? "EMFILE" : "other";
    printf("%s %d%s%s\n", what, r, r < 0 ? " " : "", r < 0 ? e : "");
}

static void cat(const char *path)
{
    char buf[256];
    int fd = open(path, O_RDONLY);
    int n = (int)read(fd, buf, sizeof buf - 1);
    close(fd);
    buf[n > 0 ? n : 0] = '\0';
    for (char *q = buf; *q; q++)
        if (*q == '\n')
            *q = '|';   // 1 行に（画面の試験が、ファイルに向けた間の行と見分けられるように）
    printf("%s: [%s]\n", path, buf);
}

// いちばん小さい空いている番号（Monocs ではサービスが使っている番号が間に入ることがある）
static int lowest_free(void)
{
    int fd = open("/dev/null", O_RDONLY);
    close(fd);
    return fd;
}

int main(void)
{
    // 1. ファイル: 位置を分け合う。元を閉じても残る
    int a = open("d1.txt", O_WRONLY | O_CREAT | O_TRUNC, 0644);
    int want = lowest_free();
    int b = dup(a);
    printf("dup gives next %d\n", b == want);
    write(a, "abc", 3);
    write(b, "def", 3);
    printf("shared offset %ld %ld\n", (long)lseek(a, 0, SEEK_CUR), (long)lseek(b, 0, SEEK_CUR));
    lseek(b, 1, SEEK_SET);
    write(a, "X", 1);
    show("close a", close(a));
    show("close a again", close(a));
    write(b, "Y", 1);
    show("close b", close(b));
    show("close b again", close(b));
    cat("d1.txt");

    // 2. dup2・dup3・fcntl
    a = open("d1.txt", O_RDONLY);
    show("dup2 same", dup2(a, a) == a);
    show("dup2 bad old", dup2(200, 150));
    show("dup2 bad new", dup2(a, -1));
    show("dup2 too big", dup2(a, 1 << 30));
    show("dup bad", dup(-1));
    show("dup3 same", dup3(a, a, 0));
    show("dup3 bad flags", dup3(a, 100, 12345));
    int c = dup2(a, 100);
    show("dup2 100", c);
    char ch;
    read(c, &ch, 1);
    printf("read via 100 %c, offset via a %ld\n", ch, (long)lseek(a, 0, SEEK_CUR));
    int e = fcntl(a, F_DUPFD, 120);
    show("F_DUPFD 120", e);
    show("F_GETFD", fcntl(e, F_GETFD));
    int g = fcntl(a, F_DUPFD_CLOEXEC, 120);
    show("F_DUPFD_CLOEXEC 121", g);
    show("F_GETFD cloexec", fcntl(g, F_GETFD));
    fcntl(g, F_SETFD, 0);
    show("F_GETFD cleared", fcntl(g, F_GETFD));
    int h = dup3(a, 130, O_CLOEXEC);
    show("dup3 130", h);
    show("F_GETFD dup3", fcntl(h, F_GETFD));
    // dup2 で開いている番号を置き換える（黙って閉じる）
    int other = open("d1.txt", O_RDONLY);
    show("dup2 over open", dup2(a, other) == other);
    printf("replaced offset %ld\n", (long)lseek(other, 0, SEEK_CUR));
    show("isatty dup", isatty(c));
    close(a);
    close(c);
    close(e);
    close(g);
    close(h);
    close(other);

    // 3. 標準出力を一時的にファイルへ（保存して戻す）
    fflush(stdout);
    int saved = dup(1);
    int f = open("cap.txt", O_WRONLY | O_CREAT | O_TRUNC, 0644);
    dup2(f, 1);
    close(f);
    printf("captured %d\n", 42);
    fflush(stdout);
    write(1, "raw\n", 4);
    dup2(saved, 1);
    close(saved);
    printf("back to stdout\n");
    cat("cap.txt");

    // 4. 標準エラーを標準出力へ
    fflush(stdout);
    int saved_err = dup(2);
    dup2(1, 2);
    fprintf(stderr, "stderr to stdout\n");
    dup2(saved_err, 2);
    close(saved_err);

    // 5. 標準入力をファイルから
    f = open("in.txt", O_WRONLY | O_CREAT | O_TRUNC, 0644);
    write(f, "line one\nline two\n", 18);
    close(f);
    int saved_in = dup(0);
    f = open("in.txt", O_RDONLY);
    dup2(f, 0);
    close(f);
    char line[64];
    if (fgets(line, sizeof line, stdin))
        printf("stdin: %s", line);
    char rb[32];
    int n = (int)read(0, rb, sizeof rb);
    printf("read(0) %d\n", n > 0);
    dup2(saved_in, 0);
    close(saved_in);
    clearerr(stdin);

    // 6. close(0) の後の dup はいちばん小さい番号（0）
    saved_in = dup(0);
    close(0);
    f = open("in.txt", O_RDONLY);
    show("open after close(0)", f);
    want = lowest_free();
    int z = dup(f);
    printf("dup after open %d\n", z == want);
    n = (int)read(0, rb, 4);
    rb[n > 0 ? n : 0] = '\0';
    printf("read 0 [%s]\n", rb);
    close(f);
    dup2(saved_in, 0);
    close(saved_in);

    // 7. pipe: 書く口の dup が残っている間は終わりにならない
    int p[2];
    pipe(p);
    int w2 = dup(p[1]);
    close(p[1]);
    write(w2, "hi", 2);
    fd_set rs;
    FD_ZERO(&rs);
    FD_SET(p[0], &rs);
    struct timeval tv = {0, 0};
    printf("select pipe %d\n", select(p[0] + 1, &rs, NULL, NULL, &tv));
    n = (int)read(p[0], rb, sizeof rb);
    printf("pipe read %d\n", n);
    fcntl(p[0], F_SETFL, O_NONBLOCK);
    int r2 = dup(p[0]);
    n = (int)read(r2, rb, sizeof rb);
    printf("pipe empty %d %s (nonblock shared %d)\n", n, n < 0 && errno == EAGAIN ? "EAGAIN" : "?",
           (fcntl(r2, F_GETFL) & O_NONBLOCK) != 0);
    close(w2);
    n = (int)read(r2, rb, sizeof rb);
    printf("pipe eof %d\n", n);
    close(p[0]);
    close(r2);

    // 8. fdopen(dup(fd))
    f = open("d1.txt", O_RDONLY);
    FILE *fp = fdopen(dup(f), "r");
    close(f);
    int k = fgetc(fp);
    printf("fdopen dup %c\n", k);
    fclose(fp);

    // 9. dup2(f, 1) の間の system(): 子の出力も f へ。子のリダイレクトは子の中だけ勝つ
    fflush(stdout);
    saved = dup(1);
    f = open("sys.txt", O_WRONLY | O_CREAT | O_TRUNC, 0644);
    dup2(f, 1);
    close(f);
    printf("parent before\n");
    fflush(stdout);
    int st = system("echo from-child; echo redirected > sys2.txt; echo child-again");
    printf("parent after %d\n", st);
    fflush(stdout);
    dup2(saved, 1);
    close(saved);
    cat("sys.txt");
    cat("sys2.txt");
    unlink("sys.txt");
    unlink("sys2.txt");

    unlink("d1.txt");
    unlink("cap.txt");
    unlink("in.txt");
    printf("done\n");
    return 0;
}
