// fsck.fat -n: SD カードの FAT32 を読むだけで調べる（直さない）。dosfstools の fsck.fat -n と同じ考え方の、
// 小さなもの（2026-12-04。電源を急に切ったときに壊れていないかを、Monocs の上で確かめるため）。
//   fsck.fat [-n] [-v]           Monocs: SD カードの最初の FAT の区画
//   fsck.fat [-n] [-v] IMAGE     Linux（試験用）: イメージのファイル（MBR 付きか、区画だけ）
// 調べるもの: 2 つの FAT が同じか、フォルダをすべてたどって、ファイル・フォルダのクラスタの鎖が正しいか
// （範囲の外・途中の空き・輪・ほかと重なる（cross-link）・大きさと長さが合わない）、「.」「..」、長い名前の
// 印（チェックサム）、どこからもたどれない使用中のクラスタ（lost）、FSInfo の空きの数。
// 終了の値: 0 = 問題なし、1 = 問題あり、2 = 読めない。FSInfo の空きの数の違いは問題に数えない（注意だけ）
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
static int verbose;
static long problems, files, dirs;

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

static uint16_t le16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
static uint32_t le32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }

static void problem(const char *fmt, const char *path, unsigned long a, unsigned long b)
{
    problems++;
    if (problems <= 200) {
        printf("%s: ", path);
        printf(fmt, a, b);
        printf("\n");
    } else if (problems == 201) {
        printf("(more problems are not shown)\n");
    }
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
                uint32_t got = follow(path, start, NULL, 0);
                if (got != want)
                    problem("has %lu clusters but its size needs %lu", path, got, want);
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

int main(int argc, char **argv)
{
    const char *image = NULL;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-n"))
            continue;       // いつも読むだけ
        else if (!strcmp(argv[i], "-v"))
            verbose = 1;
        else if (argv[i][0] == '-') {
            fprintf(stderr, "usage: fsck.fat [-n] [-v]%s\n", ON_MONOCS ? "" : " IMAGE");
            return 2;
        } else
            image = argv[i];
    }
#if ON_MONOCS
    (void)image;
    monocs_disk_sync(true);     // まだ書いていない分を書き出してから、カードを直接読む
#else
    if (!image || (image_fd = open(image, O_RDONLY)) < 0) {
        fprintf(stderr, "fsck.fat: give an image file\n");
        return 2;
    }
#endif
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
    if (!fat || !owned || !other) {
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
                differ += (a[k] & FAT_MASK) != (((const uint32_t *)b)[k] & FAT_MASK);
        }
    free(other);
    if (differ)
        problem("the FATs differ in %lu entries%.0lu", "FAT", differ, 0);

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
    if (lost)
        problem("%lu clusters in %lu chains are in use but belong to no file (lost)", "FAT", lost, lost_chains);
    uint8_t fi[SECTOR];
    if (fsinfo_sector && read_sectors(fsinfo_sector, 1, fi) == 0 && le32(fi) == 0x41615252 &&
        le32(fi + 484) == 0x61417272) {
        uint32_t said = le32(fi + 488);
        if (said != 0xFFFFFFFF && said != free_count)
            printf("note: FSInfo says %lu free clusters, but %lu are free (harmless)\n", (unsigned long)said,
                   free_count);
    }
    printf("%ld files, %ld folders, %lu/%lu clusters used\n", files, dirs, used, (unsigned long)nclusters);
    if (problems) {
        printf("%ld problem%s found\n", problems, problems == 1 ? "" : "s");
        return 1;
    }
    printf("no problems found\n");
    return 0;
}
