// SD カードから読んだファイルの中身を、読んだ所だけ覚える（2026-12-27。Linux のページキャッシュと同じ考え）。
// 小さなファイルは開くときに全部読んで覚える（fcache.c）が、大きなファイルは覚えず、同じ所を読むたびに SD カードから
// 読み直していた（DOOM の 28MB のデータで、時間の約 2 割）。
//
// 32KB（64 セクタ）ごとの塊で、どのセクタが入っているかの印を持つ。塊の一部だけを読んでも、残りは読みに行かない。
// 中身は「まだ書いていない分も重ねた、今の中身」: 書いたらここも新しくし（bc_put）、空いたクラスタは捨てる（bc_drop）。
// diskio.c だけが VFS のロックの中で使うので、ここはロックを取らない。BC_MAX 個までで、いっぱいなら近ごろ使っていない
// ものを使い回す。アプリのメモリが足りないときは、すべて捨てる（os/kernel/reclaim.c）

#include <stdlib.h>
#include <string.h>
#include "diskio_int.h"
#include "sd.h"

#define BC_SECTORS  64
#ifndef BC_MAX
#define BC_MAX      1024                // 32MB
#endif
#define BC_HASH     2048                // 2 の累乗

static struct {
    LBA_t tag;                          // 塊の番号（セクタ / 64）
    uint64_t valid;                     // 入っているセクタの印（0 なら空き）
    uint8_t *data;
    int16_t next;                       // 同じ枠の次（+1。0 は終わり）
    bool used_lately;
} bc[BC_MAX];
static int16_t table[BC_HASH];          // 塊の番号 → bc の番号 + 1
static unsigned filled;                 // data を持つものの数（前から詰める）
static unsigned hand;                   // 次に使い回すか調べるもの
static uint64_t hits;

static int find(LBA_t tag)
{
    int i = table[tag % BC_HASH] - 1;
    while (i >= 0 && bc[i].tag != tag)
        i = bc[i].next - 1;
    return i;
}

static void unhash(int i)
{
    int16_t *p = &table[bc[i].tag % BC_HASH];
    while (*p != i + 1)
        p = &bc[*p - 1].next;
    *p = bc[i].next;
    bc[i].valid = 0;
}

// 新しい塊。なければ、近ごろ使っていないものを使い回す。1 つもなければ -1
static int take(LBA_t tag)
{
    int i = -1;
    if (filled < BC_MAX && (bc[filled].data = vfs_block_alloc(BC_SECTORS * SD_SECTOR_SIZE)))
        i = (int)filled++;
    for (unsigned n = 0; i < 0 && n < filled * 2; n++) {
        unsigned h = hand++ % filled;
        if (!bc[h].valid || !bc[h].used_lately)
            i = (int)h;
        else
            bc[h].used_lately = false;
    }
    if (i < 0)
        return -1;
    if (bc[i].valid)
        unhash(i);
    bc[i].tag = tag;
    bc[i].next = table[tag % BC_HASH];
    table[tag % BC_HASH] = (int16_t)(i + 1);
    return i;
}

// sector から n 個（1〜64）の印
static uint64_t mask(LBA_t sector, UINT n)
{
    return (n == 64 ? ~0ull : (1ull << n) - 1) << sector % BC_SECTORS;
}

// sector から、同じ塊の中で count までの数
static UINT span(LBA_t sector, UINT count)
{
    UINT left = BC_SECTORS - sector % BC_SECTORS;
    return count < left ? count : left;
}

// 全部入っていれば写して true
bool bc_read(BYTE *buff, LBA_t sector, UINT count)
{
    if (!filled)
        return false;
    LBA_t s = sector;
    for (UINT left = count, n; left; s += n, left -= n) {
        n = span(s, left);
        int i = find(s / BC_SECTORS);
        if (i < 0 || (bc[i].valid & mask(s, n)) != mask(s, n))
            return false;
    }
    for (UINT left = count, n; left; sector += n, left -= n, buff += n * SD_SECTOR_SIZE) {
        n = span(sector, left);
        int i = find(sector / BC_SECTORS);
        bc[i].used_lately = true;
        memcpy(buff, bc[i].data + sector % BC_SECTORS * SD_SECTOR_SIZE, n * SD_SECTOR_SIZE);
    }
    hits += count;
    return true;
}

// 今の中身を入れる。create でなければ、もうある塊だけ
void bc_put(LBA_t sector, UINT count, const BYTE *data, bool create)
{
    if (!filled && !create)
        return;
    for (UINT n; count; sector += n, count -= n, data += n * SD_SECTOR_SIZE) {
        n = span(sector, count);
        int i = find(sector / BC_SECTORS);
        if (i < 0 && (!create || (i = take(sector / BC_SECTORS)) < 0))
            continue;
        memcpy(bc[i].data + sector % BC_SECTORS * SD_SECTOR_SIZE, data, n * SD_SECTOR_SIZE);
        bc[i].valid |= mask(sector, n);
    }
}

// first〜last（両端を含む）を捨てる
void bc_drop(LBA_t first, LBA_t last)
{
    LBA_t a = first / BC_SECTORS, b = last / BC_SECTORS;
    bool scan = b - a >= filled;        // 塊の数より広ければ、持っているものから探す
    for (LBA_t k = 0; k < (scan ? filled : b - a + 1); k++) {
        int i = scan ? (int)k : find(a + k);
        if (i < 0 || !bc[i].valid || bc[i].tag < a || bc[i].tag > b)
            continue;
        LBA_t from = bc[i].tag == a ? first : bc[i].tag * BC_SECTORS;
        LBA_t to = bc[i].tag == b ? last : bc[i].tag * BC_SECTORS + BC_SECTORS - 1;
        uint64_t left = bc[i].valid & ~mask(from, to - from + 1);
        if (left)
            bc[i].valid = left;
        else
            unhash(i);
    }
}

void bc_drop_all(void)
{
    for (unsigned i = 0; i < filled; i++)
        free(bc[i].data);
    memset(bc, 0, filled * sizeof bc[0]);
    memset(table, 0, sizeof table);
    filled = hand = 0;
}

size_t bc_size(uint64_t *hit_sectors)
{
    if (hit_sectors)
        *hit_sectors = hits;
    return (size_t)filled * BC_SECTORS * SD_SECTOR_SIZE;
}
