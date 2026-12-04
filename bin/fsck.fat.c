// fsck.fat: SD カードの FAT32 を調べる。dosfstools の fsck.fat と同じ考え方の、小さなもの（2026-12-04。電源を
// 急に切ったときに壊れていないかを、Monocs の上で確かめるため）。
//   fsck.fat [-n] [-v]           Monocs: SD カードの最初の FAT の区画を、読むだけで調べる
//   fsck.fat -a [-v]             Monocs: 場所が無駄になるだけの問題を直す（下）
//   fsck.fat [-n|-a] [-v] IMAGE  Linux（試験用）: イメージのファイル（MBR 付きか、区画だけ）
// -a（-y も同じ）で直すのは、電源が切れたときに残りうる、場所が無駄になるだけのものだけ: どのファイルにも属さない
// クラスタを空きに、ファイルの鎖が大きさより長ければ余りを空きに、2 つ目の FAT を 1 つ目と同じに、FSInfo の空きの
// 数。ほかの問題（フォルダが空きを指す、重なる…）が 1 つでもあれば、何も直さない（どのファイルのものか確かでない
// クラスタを捨てないように）。Monocs では直す間、ファイルシステムを独り占めする（monocs_fs_repair_begin）
// 調べるもの: 2 つの FAT が同じか、フォルダをすべてたどって、ファイル・フォルダのクラスタの鎖が正しいか
// （範囲の外・途中の空き・輪・ほかと重なる（cross-link）・大きさと長さが合わない）、「.」「..」、長い名前の
// 印（チェックサム）、どこからもたどれない使用中のクラスタ（lost）、FSInfo の空きの数。
// 終了の値: 0 = 問題なし、1 = 問題あり（-a ならすべて直した）、2 = 読めない、4 = -a で直せない問題が残った。
// FSInfo の空きの数の違いは問題に数えない（注意だけ）
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if __has_include(<monocs.h>)
#include <monocs.h>
#define ON_MONOCS 1
#else
#include <fcntl.h>
#include <unistd.h>
#define ON_MONOCS 0
static int image_fd = -1;
#endif

#define SECTOR 512
#define FAT_EOC 0x0FFFFFF8u     // これ以上は鎖の終わり
#define FAT_BAD 0x0FFFFFF7u
#define FAT_MASK 0x0FFFFFFFu

static uint32_t part_start;     // 区画の始まり（カードの中のセクタ番号）
static uint32_t spc;            // クラスタあたりのセクタ
static uint32_t fat_start, fat_size, nfats;   // 区画の中のセクタ
static uint32_t data_start;     // 区画の中のセクタ
static uint32_t nclusters;      // データのクラスタの数（番号は 2〜nclusters+1）
static uint32_t root_cluster, fsinfo_sector;
static uint32_t *fat;           // 1 つ目の FAT（全部）
static uint8_t *owned;          // クラスタごとに、たどれたか（1 ビット）
static int verbose, repair;
static long problems, files, dirs;
static long unfixable;          // -a で直せない問題の数
static int fsinfo_wrong;        // FSInfo の空きの数が違う（-a なら直す）
static uint8_t *fat_dirty;      // -a: 書き直す FAT のセクタ（1 ビット）
struct shorten { uint32_t start, want; };
static struct shorten *shortens;
static size_t nshortens, capshortens;

static int read_sectors(uint32_t sector, uint32_t count, void *buf)
{
#if ON_MONOCS
    return monocs_disk_read(part_start + sector, count, buf);
#else
    off_t off = ((off_t)part_start + sector) * SECTOR;
    size_t n = (size_t)count * SECTOR;
    return pread(image_fd, buf, n, off) == (ssize_t)n ? 0 : -1;
#endif
}

static int write_sectors(uint32_t sector, uint32_t count, const void *buf)
{
#if ON_MONOCS
    return monocs_disk_write(part_start + sector, count, buf);
#else
    off_t off = ((off_t)part_start + sector) * SECTOR;
    size_t n = (size_t)count * SECTOR;
    return pwrite(image_fd, buf, n, off) == (ssize_t)n ? 0 : -1;
#endif
}

static uint16_t le16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
static uint32_t le32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }

static void problem(const char *fmt, const char *path, unsigned long a, unsigned long b)
{
    problems++;
    unfixable++;    // 直せるものは、呼んだ側が戻す（fixable）
    if (problems <= 200) {
        printf("%s: ", path);
        printf(fmt, a, b);
        printf("\n");
    } else if (problems == 201) {
        printf("(more problems are not shown)\n");
    }
}

static void fixable(void) { unfixable--; }

static void set_fat(uint32_t c, uint32_t v)
{
    fat[c] = (fat[c] & ~FAT_MASK) | (v & FAT_MASK);
    uint32_t sec = c / (SECTOR / 4);
    fat_dirty[sec >> 3] |= (uint8_t)(1 << (sec & 7));
}

static int is_owned(uint32_t c) { return owned[c >> 3] >> (c & 7) & 1; }
static void set_owned(uint32_t c) { owned[c >> 3] |= (uint8_t)(1 << (c & 7)); }
static int valid_cluster(uint32_t c) { return c >= 2 && c < nclusters + 2; }

// start から鎖をたどって、たどれたクラスタに印を付ける。クラスタの数（問題があればそこまで）
static uint32_t follow(const char *path, uint32_t start, uint32_t *out, uint32_t max_out)
{
    uint32_t n = 0;
    for (uint32_t c = start;;) {
        if (!valid_cluster(c)) {
            problem("the chain points outside the disk (cluster %lu, after %lu clusters)", path, c, n);
            return n;
        }
        if (is_owned(c)) {
            problem("cluster %lu is shared with another file, or the chain loops (after %lu clusters)", path, c, n);
            return n;
        }
        set_owned(c);
        if (out && n < max_out)
            out[n] = c;
        n++;
        uint32_t next = fat[c] & FAT_MASK;
        if (next >= FAT_EOC)
            return n;
        if (next == 0) {
            problem("the chain runs into a free cluster (cluster %lu, after %lu clusters)", path, c, n);
            return n;
        }
        if (next == FAT_BAD) {
            problem("the chain runs into a bad cluster (cluster %lu, after %lu clusters)", path, c, n);
            return n;
        }
        c = next;
    }
}

static uint8_t lfn_checksum(const uint8_t *name83)
{
    uint8_t s = 0;
    for (int i = 0; i < 11; i++)
        s = (uint8_t)(((s & 1) << 7) + (s >> 1) + name83[i]);
    return s;
}

// 8.3 の名前を読める形に（長い名前は使わない: 場所の表示だけなので）
static void short_name(const uint8_t *e, char *out)
{
    int k = 0;
    for (int i = 0; i < 8 && e[i] != ' '; i++)
        out[k++] = (char)e[i];
    if (e[8] != ' ') {
        out[k++] = '.';
        for (int i = 8; i < 11 && e[i] != ' '; i++)
            out[k++] = (char)e[i];
    }
    out[k] = 0;
}

struct dirjob {
    uint32_t cluster, parent;   // parent: 親のフォルダのクラスタ（ルートは 0）
    char path[256];
};

static struct dirjob *stack;
static size_t nstack, capstack;

static void push_dir(uint32_t cluster, uint32_t parent, const char *path)
{
    if (nstack == capstack) {
        capstack = capstack ? capstack * 2 : 64;
        stack = realloc(stack, capstack * sizeof *stack);
        if (!stack) {
            perror("fsck.fat");
            exit(2);
        }
    }
    stack[nstack].cluster = cluster;
    stack[nstack].parent = parent;
    snprintf(stack[nstack].path, sizeof stack[nstack].path, "%s", path);
    nstack++;
}

static void check_dir(const struct dirjob *d)
{
    uint32_t csize = spc * SECTOR;
    // フォルダのクラスタは、親が見つけたときに印を付けてある。鎖を集め直す（印は付けない）
    uint32_t maxc = 1 << 16, n = 0;
    uint32_t *chain = malloc(maxc * sizeof *chain);
    for (uint32_t c = d->cluster; valid_cluster(c) && n < maxc;) {
        chain[n++] = c;
        uint32_t next = fat[c] & FAT_MASK;
        if (next >= FAT_EOC || next == 0 || next == FAT_BAD)
            break;
        c = next;
    }
    uint8_t *buf = malloc(csize);
    uint8_t lfn_sum = 0;
    int lfn_pending = 0, index = 0, ended = 0;
    for (uint32_t k = 0; k < n && !ended; k++) {
        if (read_sectors(data_start + (chain[k] - 2) * spc, spc, buf) < 0) {
            problem("cannot read the folder (cluster %lu)%.0lu", d->path, chain[k], 0);
            break;
        }
        for (uint32_t off = 0; off < csize; off += 32, index++) {
            const uint8_t *e = buf + off;
            if (e[0] == 0) {
                ended = 1;
                break;
            }
            if (e[0] == 0xE5) {
                lfn_pending = 0;
                continue;
            }
            uint8_t attr = e[11];
            if ((attr & 0x3F) == 0x0F) {        // 長い名前のかけら
                if (e[0] & 0x40) {
                    lfn_pending = 1;
                    lfn_sum = e[13];
                } else if (!lfn_pending || e[13] != lfn_sum) {
                    lfn_pending = 0;
                }
                continue;
            }
            char name[16], path[256];
            short_name(e, name);
            snprintf(path, sizeof path, "%s/%s", strcmp(d->path, "/") ? d->path : "", name);
            if (lfn_pending && lfn_checksum(e) != lfn_sum)
                problem("the long name does not belong to this entry (checksum)%.0lu%.0lu", path, 0, 0);
            lfn_pending = 0;
            if (attr & 0x08)                     // ボリュームの名前
                continue;
            uint32_t start = (uint32_t)le16(e + 20) << 16 | le16(e + 26);
            uint32_t size = le32(e + 28);
            if (d->cluster != root_cluster && index < 2) {
                // 「.」と「..」（ルートでないフォルダの最初の 2 つ）
                const char *want = index == 0 ? ".          " : "..         ";
                uint32_t want_c = index == 0 ? d->cluster : (d->parent == root_cluster ? 0 : d->parent);
                if (memcmp(e, want, 11) != 0 || !(attr & 0x10))
                    problem("entry %lu should be the folder '.' or '..'%.0lu", d->path, (unsigned long)index, 0);
                else if (start != want_c)
                    problem("'..' or '.' points to cluster %lu (should be %lu)", d->path, start, want_c);
                continue;
            }
            if (attr & 0x10) {
                dirs++;
                if (!valid_cluster(start)) {
                    problem("the folder starts outside the disk (cluster %lu)%.0lu", path, start, 0);
                    continue;
                }
                if (is_owned(start)) {
                    problem("the folder's cluster %lu is shared with another file%.0lu", path, start, 0);
                    continue;
                }
                follow(path, start, NULL, 0);
                push_dir(start, d->cluster, path);
            } else {
                files++;
                uint32_t want = (uint32_t)(((uint64_t)size + csize - 1) / csize);
                if (start == 0) {
                    if (size != 0)
                        problem("has size %lu but no clusters%.0lu", path, size, 0);
                    continue;
                }
                long before = problems;
                uint32_t got = follow(path, start, NULL, 0);
                if (got != want) {
                    problem("has %lu clusters but its size needs %lu", path, got, want);
                    if (got > want && want > 0 && problems == before + 1) {
                        fixable();      // 鎖のほかに問題がなく、長いだけ
                        if (nshortens == capshortens) {
                            capshortens = capshortens ? capshortens * 2 : 16;
                            shortens = realloc(shortens, capshortens * sizeof *shortens);
                            if (!shortens) {
                                perror("fsck.fat");
                                exit(2);
                            }
                        }
                        shortens[nshortens++] = (struct shorten){start, want};
                    }
                }
            }
            if (verbose)
                printf("%s %lu\n", path, (unsigned long)size);
        }
    }
    if (!ended && n > 0 && n == maxc)
        problem("the folder is too long to check%.0lu%.0lu", d->path, 0, 0);
    free(buf);
    free(chain);
}

// -a: 直せる問題だけのときに呼ぶ。鎖の余り・どのファイルにも属さないクラスタを空きにし、変えた FAT のセクタを
// すべての FAT に書き、FSInfo の空きの数を直す。1（直した）か 2（書けない）
static int fix(unsigned long lost, unsigned long free_count)
{
    unsigned long freed_tail = 0;
    for (size_t i = 0; i < nshortens; i++) {
        uint32_t c = shortens[i].start;
        for (uint32_t k = 1; k < shortens[i].want; k++)
            c = fat[c] & FAT_MASK;
        uint32_t next = fat[c] & FAT_MASK;
        set_fat(c, 0x0FFFFFFF);
        while (valid_cluster(next)) {
            uint32_t after = fat[next] & FAT_MASK;
            set_fat(next, 0);
            freed_tail++;
            next = after;
        }
    }
    for (uint32_t c = 2; c < nclusters + 2; c++) {
        uint32_t v = fat[c] & FAT_MASK;
        if (v != 0 && v != FAT_BAD && !is_owned(c))
            set_fat(c, 0);
    }
    unsigned long sectors = 0;
    for (uint32_t sec = 0; sec < fat_size; sec++) {
        if (!(fat_dirty[sec >> 3] >> (sec & 7) & 1))
            continue;
        for (uint32_t f = 0; f < nfats; f++)
            if (write_sectors(fat_start + f * fat_size + sec, 1, (uint8_t *)fat + (size_t)sec * SECTOR) < 0) {
                fprintf(stderr, "fsck.fat: cannot write the FAT\n");
                return 2;
            }
        sectors++;
    }
    free_count += lost + freed_tail;
    uint8_t fi[SECTOR];
    if (fsinfo_sector && read_sectors(fsinfo_sector, 1, fi) == 0 && le32(fi) == 0x41615252 &&
        le32(fi + 484) == 0x61417272) {
        fi[488] = (uint8_t)free_count;
        fi[489] = (uint8_t)(free_count >> 8);
        fi[490] = (uint8_t)(free_count >> 16);
        fi[491] = (uint8_t)(free_count >> 24);
        if (write_sectors(fsinfo_sector, 1, fi) < 0) {
            fprintf(stderr, "fsck.fat: cannot write FSInfo\n");
            return 2;
        }
    }
    printf("fixed: freed %lu lost clusters and %lu clusters past the end of %zu files; wrote %lu FAT sectors "
           "to all %lu FATs\n", lost, freed_tail, nshortens, sectors, (unsigned long)nfats);
    return 1;
}

static int check(void)
{
    uint8_t s0[SECTOR];
    part_start = 0;
    if (read_sectors(0, 1, s0) < 0) {
        fprintf(stderr, "fsck.fat: cannot read the card\n");
        return 2;
    }
    // MBR なら最初の FAT32 の区画へ（区画だけのイメージなら、最初のセクタが BPB）
    if (!(le16(s0 + 11) == SECTOR && s0[16] >= 1 && le16(s0 + 510) == 0xAA55 && s0[13] != 0)) {
        for (int p = 0; p < 4; p++) {
            const uint8_t *pe = s0 + 446 + p * 16;
            if (pe[4] == 0x0B || pe[4] == 0x0C) {
                part_start = le32(pe + 8);
                break;
            }
        }
        if (!part_start || read_sectors(0, 1, s0) < 0) {
            fprintf(stderr, "fsck.fat: no FAT32 partition\n");
            return 2;
        }
    }
    if (le16(s0 + 11) != SECTOR || le16(s0 + 22) != 0 || le32(s0 + 36) == 0) {
        fprintf(stderr, "fsck.fat: not FAT32 with 512-byte sectors\n");
        return 2;
    }
    spc = s0[13];
    fat_start = le16(s0 + 14);
    nfats = s0[16];
    fat_size = le32(s0 + 36);
    root_cluster = le32(s0 + 44);
    fsinfo_sector = le16(s0 + 48);
    uint32_t total = le16(s0 + 19) ? le16(s0 + 19) : le32(s0 + 32);
    data_start = fat_start + nfats * fat_size;
    nclusters = (total - data_start) / spc;
    if (nclusters + 2 > fat_size * (SECTOR / 4))
        nclusters = fat_size * (SECTOR / 4) - 2;

    // 1 つ目の FAT を全部読み、2 つ目と比べる（1MB ずつ）
    size_t fat_bytes = (size_t)fat_size * SECTOR;
    fat = malloc(fat_bytes);
    owned = calloc((nclusters + 2 + 7) / 8, 1);
    uint8_t *other = malloc(1 << 20);
    fat_dirty = calloc((fat_size + 7) / 8, 1);
    if (!fat || !owned || !other || !fat_dirty) {
        fprintf(stderr, "fsck.fat: out of memory\n");
        return 2;
    }
    uint32_t chunk = (1 << 20) / SECTOR;
    for (uint32_t s = 0; s < fat_size; s += chunk) {
        uint32_t n = fat_size - s < chunk ? fat_size - s : chunk;
        if (read_sectors(fat_start + s, n, (uint8_t *)fat + (size_t)s * SECTOR) < 0) {
            fprintf(stderr, "fsck.fat: cannot read the FAT\n");
            return 2;
        }
    }
    unsigned long differ = 0;
    for (uint32_t f = 1; f < nfats; f++)
        for (uint32_t s = 0; s < fat_size; s += chunk) {
            uint32_t n = fat_size - s < chunk ? fat_size - s : chunk;
            if (read_sectors(fat_start + f * fat_size + s, n, other) < 0) {
                fprintf(stderr, "fsck.fat: cannot read FAT %lu\n", (unsigned long)f + 1);
                return 2;
            }
            const uint32_t *a = (const uint32_t *)((uint8_t *)fat + (size_t)s * SECTOR), *b = (const uint32_t *)other;
            for (uint32_t k = 0; k < n * (SECTOR / 4); k++)
                if ((a[k] & FAT_MASK) != (((const uint32_t *)b)[k] & FAT_MASK)) {
                    differ++;
                    uint32_t sec = s + k / (SECTOR / 4);    // -a で 1 つ目を写す
                    fat_dirty[sec >> 3] |= (uint8_t)(1 << (sec & 7));
                }
        }
    free(other);
    if (differ) {
        problem("the FATs differ in %lu entries%.0lu", "FAT", differ, 0);
        fixable();      // FatFs は 1 つ目を使い、Monocs は 1 つ目を先に書く: 1 つ目を写す
    }

    // フォルダをたどる
    if (!valid_cluster(root_cluster)) {
        problem("the root folder starts outside the disk (cluster %lu)%.0lu", "/", root_cluster, 0);
    } else {
        follow("/", root_cluster, NULL, 0);
        push_dir(root_cluster, 0, "/");
        while (nstack > 0) {
            struct dirjob d = stack[--nstack];
            check_dir(&d);
        }
    }

    // どこからもたどれない使用中のクラスタ、空きの数
    unsigned long lost = 0, lost_chains = 0, used = 0, free_count = 0;
    for (uint32_t c = 2; c < nclusters + 2; c++) {
        uint32_t v = fat[c] & FAT_MASK;
        if (v == 0) {
            free_count++;
            continue;
        }
        if (v == FAT_BAD)
            continue;
        used++;
        if (!is_owned(c)) {
            lost++;
            // 鎖の頭（ほかのたどれないクラスタから指されていない）を数えるのは手間なので、終わりの数で数える
            if (v >= FAT_EOC)
                lost_chains++;
        }
    }
    if (lost) {
        problem("%lu clusters in %lu chains are in use but belong to no file (lost)", "FAT", lost, lost_chains);
        fixable();
    }
    uint8_t fi[SECTOR];
    if (fsinfo_sector && read_sectors(fsinfo_sector, 1, fi) == 0 && le32(fi) == 0x41615252 &&
        le32(fi + 484) == 0x61417272) {
        uint32_t said = le32(fi + 488);
        if (said != 0xFFFFFFFF && said != free_count) {
            printf("note: FSInfo says %lu free clusters, but %lu are free (harmless)\n", (unsigned long)said,
                   free_count);
            fsinfo_wrong = 1;
        }
    }
    printf("%ld files, %ld folders, %lu/%lu clusters used\n", files, dirs, used, (unsigned long)nclusters);
    if (repair && !problems && fsinfo_wrong)
        return fix(0, free_count);
    if (repair && problems) {
        printf("%ld problem%s found\n", problems, problems == 1 ? "" : "s");
        if (unfixable) {
            printf("not fixed: %ld of them %s more than wasted space (fix them on a PC)\n", unfixable,
                   unfixable == 1 ? "is" : "are");
            return 4;
        }
        return fix(lost, free_count);
    }
    if (problems) {
        printf("%ld problem%s found\n", problems, problems == 1 ? "" : "s");
        return 1;
    }
    printf("no problems found\n");
    return 0;
}

int main(int argc, char **argv)
{
    const char *image = NULL;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-n"))
            repair = 0;
        else if (!strcmp(argv[i], "-a") || !strcmp(argv[i], "-y"))
            repair = 1;
        else if (!strcmp(argv[i], "-v"))
            verbose = 1;
        else if (argv[i][0] == '-') {
            fprintf(stderr, "usage: fsck.fat [-n|-a] [-v]%s\n", ON_MONOCS ? "" : " IMAGE");
            return 2;
        } else
            image = argv[i];
    }
#if ON_MONOCS
    (void)image;
    if (repair)
        monocs_fs_repair_begin();   // 独り占めして、開いているファイルと遅らせている書き込みを書き出す
    else
        monocs_disk_sync(true);     // まだ書いていない分を書き出してから、カードを直接読む
    int r = check();
    if (repair)
        monocs_fs_repair_end();
    return r;
#else
    if (!image || (image_fd = open(image, repair ? O_RDWR : O_RDONLY)) < 0) {
        fprintf(stderr, "fsck.fat: give an image file\n");
        return 2;
    }
    return check();
#endif
}
