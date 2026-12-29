// 一時ファイルの試験: 引数のフォルダで、ふつうのファイルと同じに動くか（Linux の /tmp と Monocs の /dev/tmp で出力を比べる）
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static char path[64];
static const char *err(void) { return errno == ENOENT ? "ENOENT" : errno == EEXIST ? "EEXIST" : errno == EBADF ? "EBADF" : errno == EINVAL ? "EINVAL" : "?"; }
static unsigned rnd(void) { static unsigned x = 12345; x ^= x << 13; x ^= x >> 17; return x ^= x << 5; }

// 乱数の書く・読む・切る・飛ぶを、メモリの上の写しと比べる。top は大きさの上限
// floor があれば、大きさを floor の前後 2MB に保つ（16MB の境目をまたがせる）
static void mix(unsigned top, unsigned floor, int steps)
{
    unsigned char *want = calloc(1, top + 200000), *buf = malloc(200000);
    unsigned size = 0;
    int fd = open(path, O_RDWR | O_CREAT | O_TRUNC, 0600), bad = 0, over = 0;
    if (floor) {
        memset(want, 'a', size = floor);
        for (unsigned k = 0; k < floor; k += 65521) if (pwrite(fd, want + k, floor - k < 65521 ? floor - k : 65521, k) < 1) bad++;
    }
    for (int i = 0; i < steps; i++) {
        unsigned pos = rnd() % (size + 70000), n = rnd() % 200000;
        if (floor) pos = floor - 2000000 + rnd() % 3900000;
        over += size > (16u << 20);
        if (pos + n > top) { pos = rnd() % (size + 1); n = rnd() % 5000; }
        switch (rnd() % 8) {
        case 0:
            n = floor ? floor - 2000000 + rnd() % 3900000 : rnd() % (size + 3000);
            if (ftruncate(fd, n)) bad++;
            if (n < size) memset(want + n, 0, size - n);
            size = n;
            break;
        case 1: case 2: case 3:
            for (unsigned k = 0; k < n; k++) buf[k] = (unsigned char)(rnd() >> 7);
            if (rnd() & 1) { if (pwrite(fd, buf, n, pos) != (ssize_t)n) bad++; }
            else { lseek(fd, pos, SEEK_SET); if (write(fd, buf, n) != (ssize_t)n) bad++; }
            memcpy(want + pos, buf, n);
            if (n && pos + n > size) size = pos + n;
            break;
        default: {
            ssize_t e = pos < size ? (n < size - pos ? n : size - pos) : 0, g = pread(fd, buf, n, pos);
            if (g != e || memcmp(buf, want + pos, (size_t)e)) bad++;
        } }
        struct stat st;
        if (fstat(fd, &st) || st.st_size != (off_t)size || !S_ISREG(st.st_mode)) bad++;
    }
    close(fd);
    printf("mix %u: bad %d size %u over16M %d\n", top, bad, size, over);
    free(want); free(buf);
}

int main(int argc, char **argv)
{
    snprintf(path, sizeof path, "%s/.mftest", argv[1]);
    char b[64];
    struct stat st;
    printf("open none: %d %s\n", open(path, O_RDONLY), err());
    printf("stat none: %d %s\n", stat(path, &st), err());
    int w = open(path, O_WRONLY | O_CREAT | O_EXCL, 0600);
    printf("create %d, again %d %s\n", w >= 0, open(path, O_WRONLY | O_CREAT | O_EXCL, 0600), err());
    printf("write %zd, read on it %zd %s\n", write(w, "hello world\n", 12), read(w, b, 1), err());
    int r = open(path, O_RDONLY);
    printf("read %zd, write on it %zd %s\n", read(r, b, sizeof b), write(r, "x", 1), err());
    printf("end %zd\n", read(r, b, 1));
    write(w, "more\n", 5);
    printf("after more %zd\n", read(r, b, sizeof b));
    printf("seek end %ld, before start %ld %s\n", (long)lseek(r, 0, SEEK_END), (long)lseek(r, -1, SEEK_SET), err());
    int a = open(path, O_WRONLY | O_APPEND);
    lseek(a, 0, SEEK_SET); write(a, "tail\n", 5); stat(path, &st);
    printf("append: size %ld\n", (long)st.st_size);
    int d = dup(r); lseek(r, 3, SEEK_SET); read(d, b, 2);
    printf("dup: %.2s at %ld\n", b, (long)lseek(r, 0, SEEK_CUR)); close(d);
    close(a);
    printf("unlink %d, open %d %s\n", unlink(path), open(path, O_RDONLY), err());
    lseek(r, 0, SEEK_SET); memset(b, 0, sizeof b); read(r, b, 11);
    printf("still readable: %s\n", b);
    printf("unlink again %d %s\n", unlink(path), err());
    close(r); close(w);
    FILE *f = fopen(path, "w+");
    for (int i = 0; i < 100000; i++) fprintf(f, "line %d\n", i);
    fflush(f); rewind(f); long sum = 0; int v;
    while (fscanf(f, " line %d", &v) == 1) sum += v;
    printf("stdio sum %ld at %ld\n", sum, ftell(f));
    fclose(f);
    mix(1000000, 0, 1000);
    if (argc > 2) mix(20000000, 16u << 20, 200);      // Monocs では 16MB を超えて SD カードに逃がすところも
    printf("remove %d\n", remove(path));
    f = popen("echo from; echo child", "r");
    while (fgets(b, sizeof b, f)) printf("popen: %s", b);
    printf("pclose %d\n", pclose(f));
    fflush(stdout);
    f = popen("tr a-z A-Z", "w"); fputs("to child\n", f); printf("pclose %d\n", pclose(f));
    return 0;
}
