// まだ書いていないセクタの表（ライトバック）: 書き込みをためて、電源がいつ切れても FAT が壊れない順番で書き出す

#include "writeback.h"
#include "ff.h"
#include <stdlib.h>
#include <string.h>
#include "sd.h"
#include "timer.h"
#include "diskio_int.h"

// ---- まだ書いていないセクタ（ライトバック） ----

#define WB_MAX          8192            // セクタ（4MB）
#define WB_HASH         16384           // 番号 → 表の位置（開番地法。2 の累乗）
#define WB_DELAY_US     1000000         // 最初の書き込みから書き出すまで
#define RUN_MAX         2048            // 1 回の書き込みのセクタ数（1MB）
#define PRE_MAX         1024            // 書き出す前の中身を覚えておく FAT のセクタ（512KB）
#define FREED_HASH      16384           // 前の書き出しの後で空いたクラスタ（番号 + 1 の開番地法。2 の累乗）
#define FREED_BIG       16              // 大きな範囲（FREED_BIG_MIN クラスタ以上）はそのまま覚える
#define FREED_BIG_MIN   256
static uint8_t wb_data[WB_MAX][SD_SECTOR_SIZE];
static LBA_t wb_sector[WB_MAX];
static bool wb_meta[WB_MAX];            // FatFs の窓（FAT・フォルダ・FSInfo）から書いたもの
static int16_t wb_pre[WB_MAX];          // FAT のセクタの、カードにある中身（pre_data の番号。-1 はなし）
UINT wb_count;
static int32_t wb_hash[WB_HASH];        // 表の位置 + 1（0 は空き）
static uint64_t wb_deadline;            // 0 なら、まだ書いていないものはない
static uint8_t run_buf[RUN_MAX * SD_SECTOR_SIZE];
static uint8_t pre_data[PRE_MAX][SD_SECTOR_SIZE];
static UINT pre_count;
static uint32_t freed_hash[FREED_HASH];
static UINT freed_count;                // freed_hash の数
static LBA_t big_first[FREED_BIG], big_last[FREED_BIG];
static UINT big_count;
static bool freed_overflow;             // 覚えきれなかった（次の書き出しまで、すべてを空いたものとみなす）
static uint64_t wb_flushes, wb_rewrites, wb_trimmed;

// 書き出しの前後に呼ぶもの（os/net/wbtrace.c。電源断の調べ用）
static void (*wb_trace)(bool after, uint32_t start, uint32_t count, const uint8_t *buf, bool ok);

void diskio_set_trace(void (*fn)(bool after, uint32_t start, uint32_t count, const uint8_t *buf, bool ok))
{
    wb_trace = fn;
}

// ---- 前の書き出しの後で空いたクラスタ（CTRL_TRIM）。カードのフォルダがまだ古いファイルとして指しているかも
// しれないので、使い直す（書き込む）前に書き出す ----

static UINT freed_slot(uint32_t c)
{
    return (UINT)((c * 2654435761u) & (FREED_HASH - 1));
}

static void freed_clear(void)
{
    if (freed_count)
        memset(freed_hash, 0, sizeof(freed_hash));
    freed_count = 0;
    big_count = 0;
    freed_overflow = false;
}

bool freed_any(void)
{
    return freed_count || big_count || freed_overflow;
}

// セクタ → クラスタの番号（データの領域でなければ 0）
static uint32_t cluster_of(LBA_t s)
{
    if (!diskio_vol || s < diskio_vol->database)
        return 0;
    return (uint32_t)((s - diskio_vol->database) / diskio_vol->csize) + 2;
}

void freed_add(LBA_t first, LBA_t last)
{
    uint32_t c1 = cluster_of(first), c2 = cluster_of(last);
    if (!c1 || c2 < c1)
        return;
    if (c2 - c1 + 1 >= FREED_BIG_MIN) {
        if (big_count == FREED_BIG) {
            freed_overflow = true;
            return;
        }
        big_first[big_count] = c1;
        big_last[big_count] = c2;
        big_count++;
        return;
    }
    for (uint32_t c = c1; c <= c2; c++) {
        if (freed_count >= FREED_HASH / 2) {
            freed_overflow = true;
            return;
        }
        UINT h = freed_slot(c);
        while (freed_hash[h] && freed_hash[h] != c + 1)
            h = (h + 1) & (FREED_HASH - 1);
        if (!freed_hash[h]) {
            freed_hash[h] = c + 1;
            freed_count++;
        }
    }
}

bool freed_since_flush(LBA_t sector)
{
    if (freed_overflow)
        return true;
    uint32_t c = cluster_of(sector);
    if (!c)
        return false;
    for (UINT i = 0; i < big_count; i++)
        if (c >= big_first[i] && c <= big_last[i])
            return true;
    if (!freed_count)
        return false;
    for (UINT h = freed_slot(c); freed_hash[h]; h = (h + 1) & (FREED_HASH - 1))
        if (freed_hash[h] == c + 1)
            return true;
    return false;
}

static UINT wb_slot(LBA_t sector)
{
    return (UINT)((sector * 2654435761u) & (WB_HASH - 1));
}

uint8_t *wb_lookup(LBA_t sector)
{
    if (!wb_count)
        return nullptr;
    for (UINT h = wb_slot(sector);; h = (h + 1) & (WB_HASH - 1)) {
        int32_t k = wb_hash[h];
        if (!k)
            return nullptr;
        if (wb_sector[k - 1] == sector)
            return wb_data[k - 1];
    }
}

static int cmp_sector(const void *a, const void *b)
{
    LBA_t x = wb_sector[*(const UINT *)a], y = wb_sector[*(const UINT *)b];
    return x < y ? -1 : x > y;
}

bool diskio_is_fat(LBA_t sector)
{
    return diskio_vol && sector >= diskio_vol->fatbase && sector < diskio_vol->fatbase + (LBA_t)diskio_vol->n_fats * diskio_vol->fsize;
}

// 書き出す順番（下の wb_flush）の組
enum { C_DATA, C_FAT, C_DIRNEW, C_DIR, C_INFO };

// クラスタ c は、この書き出しで新しく使い始めたものか（カードの FAT では空きで、今は使っている）
static bool newly_allocated(uint32_t c)
{
    LBA_t fs = diskio_vol->fatbase + c / (SD_SECTOR_SIZE / 4);
    uint8_t *now = wb_lookup(fs);
    if (!now)
        return false;       // その FAT のセクタを変えていない
    UINT k = (UINT)((now - wb_data[0]) / SD_SECTOR_SIZE);
    if (wb_pre[k] < 0)
        return false;
    uint32_t o, n;
    memcpy(&o, pre_data[wb_pre[k]] + (c % (SD_SECTOR_SIZE / 4)) * 4, 4);
    memcpy(&n, now + (c % (SD_SECTOR_SIZE / 4)) * 4, 4);
    return (o & 0x0FFFFFFFu) == 0 && (n & 0x0FFFFFFFu) != 0;
}

static int wb_class(UINT k)
{
    if (!diskio_vol)
        return C_DATA;
    LBA_t s = wb_sector[k];
    if (diskio_is_fat(s))
        return C_FAT;
    if (s < diskio_vol->fatbase)
        return C_INFO;
    if (!wb_meta[k])
        return C_DATA;
    // この書き出しで新しく使い始めたフォルダのクラスタ（フォルダを伸ばした・mkdir）は、前からあるフォルダの
    // セクタより先に書き、FAT でつなぐのは最後にする（dir_new。fat_step）
    return newly_allocated(cluster_of(s)) ? C_DIRNEW : C_DIR;
}

// この書き出しで新しく使い始めたフォルダのクラスタ（wb_flush が集める）
#define DIRNEW_MAX 1024
static uint32_t dirnew[DIRNEW_MAX];
static UINT dirnew_count;
static bool dirnew_overflow;

static bool dir_new(uint32_t c)
{
    if (dirnew_overflow)
        return true;
    for (UINT i = 0; i < dirnew_count; i++)
        if (dirnew[i] == c)
            return true;
    return false;
}

#define FAT_EOC(v)  ((v) >= 0x0FFFFFF8u)
// FAT のセクタの、先に書く形。カードの中身（wb_pre）から始めて:
//   step 0: 新しく使い始めたクラスタ（カードでは空き）の項目だけを新しい中身にする（新しい鎖の中のつなぎも）
//   step 1: さらに、終わりだったクラスタから先へのつなぎ（ファイルを伸ばした）も新しい中身にする
// 空けた・縮めた・つなぎ替えたものはカードの中身のまま（書き出しの最後に書く）。2 つに分けるのは、複数の
// セクタにまたがって伸ばしたとき、つなぎを書いたセクタだけが書けて、つないだ先の印がまだのまま切れないように
static void fat_step(UINT k, int step, uint8_t *out)
{
    const uint8_t *now = wb_data[k];
    if (wb_pre[k] < 0) {
        memcpy(out, now, SD_SECTOR_SIZE);
        return;
    }
    const uint8_t *pre = pre_data[wb_pre[k]];
    for (UINT i = 0; i < SD_SECTOR_SIZE; i += 4) {
        uint32_t o, n;
        memcpy(&o, pre + i, 4);
        memcpy(&n, now + i, 4);
        uint32_t oc = o & 0x0FFFFFFFu, nc = n & 0x0FFFFFFFu;
        // フォルダを伸ばしたつなぎ（つなぐ先が新しいフォルダのクラスタ）は最後まで書かない: フォルダの古い
        // セクタより先につなぐと、途中で切れたとき、新しいクラスタの中身が古いフォルダの終わりの印の後ろに見える
        bool take = oc == 0 || (step == 1 && FAT_EOC(oc) && nc != 0 && !dir_new(nc));
        uint32_t v = take ? n : o;
        memcpy(out + i, &v, 4);
    }
}

static bool write_run(LBA_t start, UINT n)
{
    void (*tr)(bool, uint32_t, uint32_t, const uint8_t *, bool) = wb_trace;
    if (tr)
        tr(false, (uint32_t)start, n, run_buf, false);
    bool w = sd_write((uint32_t)start, n, run_buf);
    if (tr)
        tr(true, (uint32_t)start, n, run_buf, w);
    return w;
}

// 書き出しの間だけ使う表（表の位置ごと）
static UINT order[WB_MAX];              // 番号の順
static uint8_t cls[WB_MAX];             // どの組か（wb_class）
static uint8_t need[WB_MAX];            // FAT のセクタを、どの段で書くか（ビット 0: step 0、1: step 1、2: 最後）
static uint8_t fat_img[2][PRE_MAX][SD_SECTOR_SIZE];     // FAT のセクタの、step 0・1 で書く中身

// 組に分け、番号の順に並べる
static void classify(void)
{
    dirnew_count = 0;
    dirnew_overflow = false;
    for (UINT i = 0; i < wb_count; i++) {
        order[i] = i;
        cls[i] = (uint8_t)wb_class(i);
        uint32_t c = cls[i] == C_DIRNEW ? cluster_of(wb_sector[i]) : 0;
        if (cls[i] != C_DIRNEW || dir_new(c))
            continue;
        if (dirnew_count < DIRNEW_MAX)
            dirnew[dirnew_count++] = c;
        else
            dirnew_overflow = true;
    }
    qsort(order, wb_count, sizeof(UINT), cmp_sector);
}

// FAT のセクタごとに、段ごとの中身を作り、前の段と同じ中身の段は飛ばす（classify の後に。fat_step が dirnew を見る）
static void plan_fat(void)
{
    for (UINT i = 0; i < wb_count; i++) {
        need[i] = 0;
        if (cls[i] != C_FAT)
            continue;
        if (wb_pre[i] < 0) {
            need[i] = 1;            // カードの中身を覚えられなかった: 1 回で書く
            continue;
        }
        uint8_t *i0 = fat_img[0][wb_pre[i]], *i1 = fat_img[1][wb_pre[i]];
        fat_step(i, 0, i0);
        fat_step(i, 1, i1);
        if (memcmp(i0, pre_data[wb_pre[i]], SD_SECTOR_SIZE))
            need[i] |= 1;
        if (memcmp(i1, i0, SD_SECTOR_SIZE))
            need[i] |= 2;
        if (memcmp(wb_data[i], i1, SD_SECTOR_SIZE))
            need[i] |= 4;
    }
}

// 書き出しの 1 段: 組と、FAT ならどの形か（0・1 = fat_step、2 = 最後の中身）
typedef struct {
    uint8_t cls, fat;
} Pass;

static bool in_pass(const Pass *p, UINT k)
{
    return cls[k] == p->cls && (p->cls != C_FAT || (need[k] & 1u << p->fat));
}

static const uint8_t *pass_data(const Pass *p, UINT k)
{
    return p->cls == C_FAT && wb_pre[k] >= 0 && p->fat < 2 ? fat_img[p->fat][wb_pre[k]] : wb_data[k];
}

static bool write_pass(const Pass *p)
{
    bool ok = true;
    for (UINT i = 0; i < wb_count;) {
        if (!in_pass(p, order[i])) {
            i++;
            continue;
        }
        // 同じ段で番号が続く間を 1 回の書き込みにする
        LBA_t start = wb_sector[order[i]];
        UINT n = 0;
        while (i + n < wb_count && n < RUN_MAX && wb_sector[order[i + n]] == start + n && in_pass(p, order[i + n])) {
            memcpy(run_buf + n * SD_SECTOR_SIZE, pass_data(p, order[i + n]), SD_SECTOR_SIZE);
            n++;
        }
        if (!write_run(start, n))
            ok = false;
        i += n;
    }
    return ok;
}

// すべて書き出す。電源がどこで切れても、FAT とフォルダが食い違って使っているクラスタを失わないよう、順に書く
// （2026-12-04。電源を抜く試験で、FAT を先に・フォルダを後に書く途中で切れて、フォルダが空きのクラスタを指す・
// rename した先の中身が書かれていない、が起きた。tools/test/power/）:
//   1. ファイルの中身
//   2. FAT: 新しく使うクラスタの印だけ（fat_step 0）。ここで切れると、どのファイルにも属さないクラスタが残るだけ
//   3. FAT: ファイルを伸ばしたつなぎも（fat_step 1）。ここで切れると、ファイルの鎖が大きさより長くなるだけ
//   4. この書き出しで新しく使い始めたフォルダのクラスタ（mkdir・フォルダを伸ばした）。まだどこからもたどれない
//   5. 前からあるフォルダのセクタ
//   6. FAT の残り（空けた・縮めたもの、フォルダを伸ばしたつなぎ）。ここで切れても、属さないクラスタが残るだけ
//   7. FSInfo など FAT より前のもの（空きの数は目安）
// FAT のセクタは、前の段と同じ中身になる段では書かない（ふつうはほとんどの段が飛ぶ）
// 番号が続くものは 1 回の複数ブロックの書き込みにする
bool wb_flush(void)
{
    static const Pass passes[] = {
        {C_DATA, 0}, {C_FAT, 0}, {C_FAT, 1}, {C_DIRNEW, 0}, {C_DIR, 0}, {C_FAT, 2}, {C_INFO, 0},
    };
    if (!wb_count)
        return true;
    classify();
    plan_fat();
    bool ok = true;
    for (UINT p = 0; p < sizeof passes / sizeof passes[0]; p++)
        ok &= write_pass(&passes[p]);
    wb_reset();
    wb_flushes++;
    return ok;
}

// FAT のセクタを初めて書き換えるときに、カードにある中身を覚える（書き出す 2 で使う）。セクタのキャッシュは
// まだ書き換えていない（disk_write が wb_put の後で書き換える）ので、あればそれがカードの中身
static int16_t remember_pre(LBA_t sector)
{
    if (pre_count == PRE_MAX)
        return -1;
    uint8_t *dst = pre_data[pre_count];
    uint8_t *c = sc_lookup(sector);
    if (c)
        memcpy(dst, c, SD_SECTOR_SIZE);
    else if (!sd_read((uint32_t)sector, 1, dst))
        return -1;
    return (int16_t)pre_count++;
}

bool wb_put(LBA_t sector, const BYTE *data, bool meta)
{
    uint8_t *p = wb_lookup(sector);
    if (p) {
        memcpy(p, data, SD_SECTOR_SIZE);
        wb_rewrites++;
        UINT k = (UINT)((p - wb_data[0]) / SD_SECTOR_SIZE);
        wb_meta[k] = meta;
        return true;
    }
    if ((wb_count == WB_MAX || (diskio_is_fat(sector) && pre_count == PRE_MAX)) && !wb_flush())
        return false;
    int16_t pre = diskio_is_fat(sector) ? remember_pre(sector) : -1;
    UINT k = wb_count++;
    wb_sector[k] = sector;
    wb_meta[k] = meta;
    wb_pre[k] = pre;
    memcpy(wb_data[k], data, SD_SECTOR_SIZE);
    UINT h = wb_slot(sector);
    while (wb_hash[h])
        h = (h + 1) & (WB_HASH - 1);
    wb_hash[h] = (int32_t)k + 1;
    if (!wb_deadline)
        wb_deadline = timer_now_us() + WB_DELAY_US;
    return true;
}

bool diskio_writeback(bool force)
{
    if (!wb_count || (!force && timer_now_us() < wb_deadline))
        return true;
    return wb_flush();
}

void diskio_writeback_info(unsigned *dirty, uint64_t *flushes, uint64_t *rewrites, uint64_t *trimmed)
{
    *dirty = wb_count;
    *flushes = wb_flushes;
    *rewrites = wb_rewrites;
    if (trimmed)
        *trimmed = wb_trimmed;
}

// 消えたクラスタの範囲 [first, last] の、まだ書いていないセクタを捨てる（CTRL_TRIM）。表を詰め直して、引く表を作り直す
static UINT hash_at(UINT k)          // 表の位置 k を指している枠
{
    UINT h = wb_slot(wb_sector[k]);
    while (wb_hash[h] != (int32_t)k + 1)
        h = (h + 1) & (WB_HASH - 1);
    return h;
}

// 1 つ抜く。空いた所には、終わりのものを持ってくる（書き出すときに番号順に並べるので、表の順は問わない）
static void wb_remove(UINT k)
{
    // 抜いた枠の後ろに続くもののうち、その枠を通って探すものを詰める
    UINT hole = hash_at(k);
    for (UINT i = (hole + 1) & (WB_HASH - 1); wb_hash[i]; i = (i + 1) & (WB_HASH - 1)) {
        UINT home = wb_slot(wb_sector[wb_hash[i] - 1]);
        if (((i - home) & (WB_HASH - 1)) >= ((i - hole) & (WB_HASH - 1))) {
            wb_hash[hole] = wb_hash[i];
            hole = i;
        }
    }
    wb_hash[hole] = 0;
    UINT last = wb_count - 1;
    if (k != last) {
        wb_hash[hash_at(last)] = (int32_t)k + 1;
        wb_sector[k] = wb_sector[last];
        wb_meta[k] = wb_meta[last];
        wb_pre[k] = wb_pre[last];
        memcpy(wb_data[k], wb_data[last], SD_SECTOR_SIZE);
    }
    wb_count = last;
    wb_trimmed++;
}

void wb_drop_range(LBA_t first, LBA_t last)
{
    if (last - first < wb_count) {      // 小さな範囲: 1 つずつ引く（前は表を全部詰め直していた。2026-12-29）
        for (LBA_t s = first; s <= last; s++) {
            uint8_t *p = wb_lookup(s);
            if (p)
                wb_remove((UINT)((p - wb_data[0]) / SD_SECTOR_SIZE));
        }
    } else {
        for (UINT k = wb_count; k-- > 0;)       // 後ろから: 持ってくる終わりのものは、もう調べてある
            if (wb_sector[k] >= first && wb_sector[k] <= last)
                wb_remove(k);
    }
    if (!wb_count)
        wb_deadline = 0;
}

// ためたものの表を空にする（書き出した後と、書かずに捨てる diskio_discard から）
void wb_reset(void)
{
    wb_count = 0;
    pre_count = 0;
    freed_clear();
    memset(wb_hash, 0, sizeof(wb_hash));
    wb_deadline = 0;
}
