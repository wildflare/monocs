// fclose しないで終わったときの FILE の書き出し（tools/test/exitflush/run.sh が Linux と比べる。2026-12-24）
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static FILE *put(const char *name, const char *text)
{
    FILE *f = fopen(name, "w");
    fputs(text, f);
    return f;
}

// 今、ほかの人が読める大きさ（stat は使わない: Monocs では、書いている間の大きさは閉じるまで変わらない）
static long size_of(const char *name)
{
    char buf[1000];
    int fd = open(name, O_RDONLY);
    long n = fd < 0 ? -1 : (long)read(fd, buf, sizeof buf);
    close(fd);
    return n;
}

static void *thread_exit(void *arg)
{
    put("ef_thread.txt", "written by a thread\n");
    exit(arg ? 3 : 4);
}

// 3 つのスレッドで開く・閉じる・全部を書き出すを競わせる（FILE のロックを配る・返す・たどるの重なり）
static void *open_close(void *arg)
{
    for (int i = 0; i < 20000; i++) {
        FILE *f = fopen("/dev/null", "w");
        if (f)
            fclose(f);
        if (arg && i % 4 == 0)
            fflush(NULL);
    }
    return NULL;
}

static void at_exit_fn(void)
{
    put("ef_atexit.txt", "written by an atexit function\n");
}

int main(int argc, char **argv)
{
    const char *m = argc > 1 ? argv[1] : "";
    if (!strcmp(m, "return")) {
        put("ef_return.txt", "return from main\n");
        return 0;
    }
    if (!strcmp(m, "exit")) {
        put("ef_exit.txt", "exit\n");
        atexit(at_exit_fn);
        exit(2);
    }
    if (!strcmp(m, "_exit")) {
        put("ef__exit.txt", "this must not be written\n");
        _exit(0);
    }
    if (!strcmp(m, "thread")) {
        pthread_t t;
        pthread_create(&t, NULL, thread_exit, &t);
        pthread_join(t, NULL);
        pause();
    }
    if (!strcmp(m, "race")) {
        pthread_t t[2];
        for (int i = 0; i < 2; i++)
            pthread_create(&t[i], NULL, open_close, i ? &t : NULL);
        open_close(&t);
        for (int i = 0; i < 2; i++)
            pthread_join(t[i], NULL);
        // 数が残っていると、次に動くスレッドを止められず、終わりに 60 秒待つ
        pthread_create(&t[0], NULL, open_close, NULL);
        return 0;
    }
    if (!strcmp(m, "fdopen")) {
        int fd = open("ef_fdopen.txt", O_CREAT | O_TRUNC | O_WRONLY, 0644);
        FILE *f = fdopen(fd, "w");
        for (const char *p = "putc_unlocked\n"; *p; p++)
            putc_unlocked(*p, f);
        return 0;
    }
    if (!strcmp(m, "many")) {       // 200 個を開いたまま
        for (int i = 0; i < 200; i++) {
            char n[40];
            snprintf(n, sizeof n, "ef_many%d.txt", i);
            fprintf(fopen(n, "w"), "file %d\n", i);
        }
        return 0;
    }
    if (!strcmp(m, "memstream")) {  // 結果を書く変数は main のスタック。閉じずに戻っても壊れない
        char *buf = NULL;
        size_t n = 0;
        fprintf(open_memstream(&buf, &n), "never closed");
        put("ef_mem.txt", "after a memstream\n");
        return 0;
    }
    if (!strcmp(m, "append")) {     // 読み書き・追記・閉じたもの
        FILE *f = fopen("ef_append.txt", "a+");
        fputs("one\n", f);
        FILE *g = fopen("ef_closed.txt", "w");
        fputs("closed\n", g);
        fclose(g);
        return 0;
    }
    if (!strcmp(m, "nest")) {       // system() の子が終わっても、親の書きかけは書き出されない
        put("ef_parent.txt", "parent\n");
        int r = system("./ef return");
        printf("child %d, parent file %ld, child file %ld\n", r, size_of("ef_parent.txt"), size_of("ef_return.txt"));
        fflush(NULL);
        struct stat st;
        stat("ef_parent.txt", &st);
        printf("after fflush(NULL): %ld, stat %ld\n", size_of("ef_parent.txt"), (long)st.st_size);
        // 書いている間に、読む・足す・読む（キャッシュに古い中身が残らない）
        FILE *f = fopen("ef_grow.txt", "w");
        for (int i = 0; i < 3; i++) {
            fprintf(f, "line %d\n", i);
            fflush(f);
            stat("ef_grow.txt", &st);
            printf("grow %ld %ld\n", size_of("ef_grow.txt"), (long)st.st_size);
            fflush(stdout);
            system("cat ef_grow.txt");
        }
        return 0;
    }
    return 1;
}
