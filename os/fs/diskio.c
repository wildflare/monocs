// FatFs と SD カードドライバのつなぎ（物理ドライブ 0 = SD カード）
// 出典: FatFs の documents/doc/dinit.html ほか（disk_* の仕様）
//
// SD カード（実機）は、1 回の書き込み・読み出しのコマンドごとに待ちがある（書き込みは完了まで数 ms、
// 読み出しは約 0.3ms）。イメージ（tools/mkimg.sh の 64MB の FAT32）はクラスタが 1 セクタなので、
// FatFs は 1 セクタずつ読み書きし、ファイルを閉じるたびに FAT（2 つ）とディレクトリを書く。そこで:
//   書き込み: 書き込みを遅らせる（ライトバック。ユーザーと合意、2026-11-06）。まだ書いていないセクタの表
//            （最大 4MB）にためて、同じセクタの書き直しは表の中でまとめる。書き出すのは、最初の書き込みから
//            1 秒たったとき（diskio_writeback。ファイル操作のついでと、シェルが入力を待つ間）、表がいっぱいの
//            とき、sync・fsync・reboot・poweroff のとき。セクタ番号の順に並べ、続くものは 1 回の複数ブロックの
//            書き込みにする。電源が切れると、書き出す前の分（最大約 1 秒）は失われる。
//            アプリの終わりには待たない（2026-12-03。Linux と同じ。前はアプリの終わりにすべて書き出していて、
//            mi で保存して終わるのに 0.6〜1.4 秒かかった）。
//            消したファイル・置き換えたファイルのクラスタ（FatFs の FF_USE_TRIM の CTRL_TRIM）にあたる、
//            まだ書いていないセクタは捨てる（2026-12-03。Linux も消したファイルの汚れたページは書かない。
//            mi の回復用のファイル・保存の一時ファイルなど）
//   読み出し: 順に読むときの先読みと、飛び飛びの 1 セクタ（FAT・ディレクトリ）のキャッシュ。
//            まだ書いていないセクタは、表の中身を返す（読んだものの上に重ねる）
// FatFs を呼ぶのは VFS だけで、VFS のロックの中なので、ここはロックを取らない

#include "ff.h"
#include "diskio.h"
#include <stdlib.h>
#include <string.h>
#include "writeback.h"
#include "../drivers/sd.h"
#include "../drivers/timer.h"

static DSTATUS status = STA_NOINIT;

// 1 セクタずつの飛び飛びの読み出し（FAT・ディレクトリ）を覚えておく（直接マップ、2MB）。書き込みでは中身を新しくする
#define SC_ENTRIES  4096
static uint8_t sc_data[SC_ENTRIES][SD_SECTOR_SIZE];
static LBA_t sc_tag[SC_ENTRIES];    // セクタ番号 + 1（0 は空き）

static uint8_t *sc_lookup(LBA_t sector)
{
    UINT i = sector % SC_ENTRIES;
    return sc_tag[i] == sector + 1 ? sc_data[i] : nullptr;
}

static void sc_insert(LBA_t sector, const BYTE *data)
{
    UINT i = sector % SC_ENTRIES;
    sc_tag[i] = sector + 1;
    memcpy(sc_data[i], data, SD_SECTOR_SIZE);
}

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
static UINT wb_count;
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
static uint64_t wb_flushes, wb_rewrites, wb_trimmed, wb_reuse_flushes;
static FATFS *vol;                      // 区画の配置（diskio_set_volume。なければ順番を考えずに書く）
// 書き出しの前後に呼ぶもの（os/net/wbtrace.c。電源断の調べ用）
static void (*wb_trace)(bool after, uint32_t start, uint32_t count, const uint8_t *buf, bool ok);

void diskio_set_trace(void (*fn)(bool after, uint32_t start, uint32_t count, const uint8_t *buf, bool ok))
{
    wb_trace = fn;
}

void diskio_set_volume(void *fs)
{
    vol = fs;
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

static bool freed_any(void)
{
    return freed_count || big_count || freed_overflow;
}

// セクタ → クラスタの番号（データの領域でなければ 0）
static uint32_t cluster_of(LBA_t s)
{
    if (!vol || s < vol->database)
        return 0;
    return (uint32_t)((s - vol->database) / vol->csize) + 2;
}

static void freed_add(LBA_t first, LBA_t last)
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

static bool freed_since_flush(LBA_t sector)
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

static uint8_t *wb_lookup(LBA_t sector)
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

static bool is_fat(LBA_t sector)
{
    return vol && sector >= vol->fatbase && sector < vol->fatbase + (LBA_t)vol->n_fats * vol->fsize;
}

// 書き出す順番（下の wb_flush）の組
enum { C_DATA, C_FAT, C_DIRNEW, C_DIR, C_INFO };

// クラスタ c は、この書き出しで新しく使い始めたものか（カードの FAT では空きで、今は使っている）
static bool newly_allocated(uint32_t c)
{
    LBA_t fs = vol->fatbase + c / (SD_SECTOR_SIZE / 4);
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
    if (!vol)
        return C_DATA;
    LBA_t s = wb_sector[k];
    if (is_fat(s))
        return C_FAT;
    if (s < vol->fatbase)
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
static bool wb_flush(void)
{
    if (!wb_count)
        return true;
    static UINT order[WB_MAX];
    static uint8_t cls[WB_MAX];
    // FAT のセクタごとに、どの段で書くか（前の段と同じ中身なら書かない）。中身は fat_img に作っておく
    static uint8_t need[WB_MAX];        // ビット 0: step 0、1: step 1、2: 最後
    static uint8_t fat_img[2][PRE_MAX][SD_SECTOR_SIZE];
    dirnew_count = 0;
    dirnew_overflow = false;
    for (UINT i = 0; i < wb_count; i++) {
        order[i] = i;
        cls[i] = (uint8_t)wb_class(i);
        if (cls[i] == C_DIRNEW) {
            uint32_t c = cluster_of(wb_sector[i]);
            if (!dir_new(c)) {
                if (dirnew_count < DIRNEW_MAX)
                    dirnew[dirnew_count++] = c;
                else
                    dirnew_overflow = true;
            }
        }
    }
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
        const uint8_t *pre = pre_data[wb_pre[i]];
        if (memcmp(i0, pre, SD_SECTOR_SIZE))
            need[i] |= 1;
        if (memcmp(i1, i0, SD_SECTOR_SIZE))
            need[i] |= 2;
        if (memcmp(wb_data[i], i1, SD_SECTOR_SIZE))
            need[i] |= 4;
    }
    qsort(order, wb_count, sizeof(UINT), cmp_sector);
    bool ok = true;
    // 段: 組と、FAT ならどの形か（0・1 = fat_step、2 = 最後の中身）
    static const struct { uint8_t cls, fat; } passes[] = {
        {C_DATA, 0}, {C_FAT, 0}, {C_FAT, 1}, {C_DIRNEW, 0}, {C_DIR, 0}, {C_FAT, 2}, {C_INFO, 0},
    };
    for (UINT p = 0; p < sizeof passes / sizeof passes[0]; p++) {
        uint8_t c = passes[p].cls, bit = (uint8_t)(1u << passes[p].fat);
        for (UINT i = 0; i < wb_count;) {
            UINT k = order[i];
            if (cls[k] != c || (c == C_FAT && !(need[k] & bit))) {
                i++;
                continue;
            }
            // 同じ段で番号が続く間を 1 回の書き込みにする
            UINT n = 0;
            LBA_t start = wb_sector[k];
            while (i + n < wb_count && n < RUN_MAX) {
                UINT q = order[i + n];
                if (wb_sector[q] != start + n || cls[q] != c || (c == C_FAT && !(need[q] & bit)))
                    break;
                const uint8_t *src = wb_data[q];
                if (c == C_FAT && wb_pre[q] >= 0 && passes[p].fat < 2)
                    src = fat_img[passes[p].fat][wb_pre[q]];
                memcpy(run_buf + n * SD_SECTOR_SIZE, src, SD_SECTOR_SIZE);
                n++;
            }
            if (!write_run(start, n))
                ok = false;
            i += n;
        }
    }
    wb_count = 0;
    memset(wb_hash, 0, sizeof(wb_hash));
    wb_deadline = 0;
    pre_count = 0;
    freed_clear();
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

static bool wb_put(LBA_t sector, const BYTE *data, bool meta)
{
    uint8_t *p = wb_lookup(sector);
    if (p) {
        memcpy(p, data, SD_SECTOR_SIZE);
        wb_rewrites++;
        UINT k = (UINT)((p - wb_data[0]) / SD_SECTOR_SIZE);
        wb_meta[k] = meta;
        return true;
    }
    if ((wb_count == WB_MAX || (is_fat(sector) && pre_count == PRE_MAX)) && !wb_flush())
        return false;
    int16_t pre = is_fat(sector) ? remember_pre(sector) : -1;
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

uint64_t diskio_reuse_flushes(void)
{
    return wb_reuse_flushes;
}

// 消えたクラスタの範囲 [first, last] の、まだ書いていないセクタを捨てる（CTRL_TRIM）。表を詰め直して、引く表を作り直す
static void wb_drop_range(LBA_t first, LBA_t last)
{
    UINT n = 0;
    for (UINT k = 0; k < wb_count; k++) {
        if (wb_sector[k] >= first && wb_sector[k] <= last)
            continue;
        if (n != k) {
            wb_sector[n] = wb_sector[k];
            wb_meta[n] = wb_meta[k];
            wb_pre[n] = wb_pre[k];
            memcpy(wb_data[n], wb_data[k], SD_SECTOR_SIZE);
        }
        n++;
    }
    if (n == wb_count)
        return;
    wb_trimmed += wb_count - n;
    wb_count = n;
    memset(wb_hash, 0, sizeof(wb_hash));
    for (UINT k = 0; k < n; k++) {
        UINT h = wb_slot(wb_sector[k]);
        while (wb_hash[h])
            h = (h + 1) & (WB_HASH - 1);
        wb_hash[h] = (int32_t)k + 1;
    }
    if (!n)
        wb_deadline = 0;
}

// ---- 先読みと、1 セクタの読み出しのキャッシュ ----

// 先読み: 前の読み出しの直後のセクタを読むとき（順に読んでいるとき）は、まとめて読み、
// 続く読み出しはそこから返す。まとめる量は 8 セクタから始めて、順に読み続ける間は倍にしていく（RA_MAX まで）。
// 小さなファイルやディレクトリで大きく読みすぎないように。飛び飛びの読み出しは先読みしない
#define RA_MAX      128     // セクタ（64KB）
#define RA_MIN      8
static uint8_t ra_buf[RA_MAX * SD_SECTOR_SIZE];
static LBA_t ra_start;
static UINT ra_count;
static LBA_t last_read_end;     // 前の読み出しの次のセクタ
static UINT ra_window = RA_MIN;  // 次に先読みする量

static void ra_invalidate(LBA_t sector, UINT count)
{
    if (ra_count && sector < ra_start + ra_count && ra_start < sector + count)
        ra_count = 0;
}

void diskio_discard(void)
{
    wb_count = 0;
    pre_count = 0;
    freed_clear();
    memset(wb_hash, 0, sizeof(wb_hash));
    wb_deadline = 0;
    ra_count = 0;
    memset(sc_tag, 0, sizeof(sc_tag));
}

DSTATUS disk_status(BYTE pdrv)
{
    return pdrv == 0 ? status : STA_NOINIT;
}

DSTATUS disk_initialize(BYTE pdrv)
{
    if (pdrv != 0)
        return STA_NOINIT;
    if (status & STA_NOINIT) {
        if (sd_init())
            status &= ~STA_NOINIT;
    }
    return status;
}

// SD カード（と先読み・キャッシュ）から読む。まだ書いていないセクタは考えない
static DRESULT read_media2(BYTE *buff, LBA_t sector, UINT count, bool sequential);
static DRESULT read_media(BYTE *buff, LBA_t sector, UINT count, bool sequential)
{
    DRESULT r = read_media2(buff, sector, count, sequential);
    // 1 セクタの読み出しは、先読みから返したものもセクタのキャッシュに入れる（2026-11-21）。クラスタが 4KB の
    // カード（8 セクタが続く）では、ディレクトリを端から読むと「順に読んでいる」とみなされて先読みの道を通り、
    // キャッシュに入らなかった。956 個の .o があるフォルダにファイルを作るたびに SD カードから読み直し、
    // C ライブラリのビルドで 147MB を読んでいた（クラスタが 1 セクタのときは、ディレクトリのセクタが飛び飛びで、
    // キャッシュに入っていた）。まだ書いていないセクタはここまで来ない（disk_read が先に返す）
    if (r == RES_OK && count == 1)
        sc_insert(sector, buff);
    return r;
}

static DRESULT read_media2(BYTE *buff, LBA_t sector, UINT count, bool sequential)
{
    if (count == 1) {
        uint8_t *c = sc_lookup(sector);
        if (c) {
            memcpy(buff, c, SD_SECTOR_SIZE);
            return RES_OK;
        }
    }
    // 先読みした中にすべてあれば、そこから返す
    if (ra_count && sector >= ra_start && sector + count <= ra_start + ra_count) {
        memcpy(buff, ra_buf + (sector - ra_start) * SD_SECTOR_SIZE, count * SD_SECTOR_SIZE);
        return RES_OK;
    }
    if (!sequential || count >= RA_MAX) {
        return sd_read(sector, count, buff) ? RES_OK : RES_ERROR;
    }
    UINT n = ra_window < count ? count : ra_window;
    ra_window = ra_window * 2 > RA_MAX ? RA_MAX : ra_window * 2;
    if (!sd_read(sector, n, ra_buf)) {
        ra_count = 0;
        return sd_read(sector, count, buff) ? RES_OK : RES_ERROR;  // 末尾を越えたときなど
    }
    // 先読みした中に、まだ書いていないセクタがあれば、その中身にしておく。読むたびに重ねるだけでは足りない:
    // 書き出した後は「まだ書いていない」印が消えるので、先読みに残った古い中身を返してしまう
    // （ビルドで書いたばかりの .o を読み直すときに起き、libc.a に古い中身が入った）
    for (UINT k = 0; k < n && wb_count; k++) {
        uint8_t *w = wb_lookup(sector + k);
        if (w)
            memcpy(ra_buf + k * SD_SECTOR_SIZE, w, SD_SECTOR_SIZE);
    }
    ra_start = sector;
    ra_count = n;
    memcpy(buff, ra_buf, count * SD_SECTOR_SIZE);
    return RES_OK;
}

DRESULT disk_read(BYTE pdrv, BYTE *buff, LBA_t sector, UINT count)
{
    if (pdrv != 0 || count == 0)
        return RES_PARERR;
    if (status & STA_NOINIT)
        return RES_NOTRDY;
    // 順に読んでいるか（どこから返すときも数える。数えないと先読みの量が戻らず、読みすぎた）
    bool sequential = sector == last_read_end;
    last_read_end = sector + count;
    if (!sequential)
        ra_window = RA_MIN;
    // 1 セクタで、まだ書いていなければ、それを返す
    uint8_t *w = count == 1 ? wb_lookup(sector) : nullptr;
    if (w) {
        memcpy(buff, w, SD_SECTOR_SIZE);
        return RES_OK;
    }
    DRESULT r = read_media(buff, sector, count, sequential);
    if (r != RES_OK || !wb_count)
        return r;
    // まだ書いていないセクタを、読んだものの上に重ねる（先読み・キャッシュの中身は古いことがある）
    for (UINT k = 0; k < count; k++) {
        w = wb_lookup(sector + k);
        if (w)
            memcpy(buff + k * SD_SECTOR_SIZE, w, SD_SECTOR_SIZE);
    }
    return RES_OK;
}

DRESULT disk_write(BYTE pdrv, const BYTE *buff, LBA_t sector, UINT count)
{
    if (pdrv != 0 || count == 0)
        return RES_PARERR;
    if (status & STA_NOINIT)
        return RES_NOTRDY;
    ra_invalidate(sector, count);
    bool meta = vol && buff == vol->win;
    for (UINT k = 0; k < count; k++) {
        LBA_t s = sector + k;
        // 前の書き出しの後で空いたクラスタを使い直すなら、先に書き出す（カードのフォルダが古いファイルとして
        // まだ指しているかもしれない。rename で置き換えた古い中身を、新しい中身で上書きしないように）
        if (freed_any() && !is_fat(s) && freed_since_flush(s)) {
            wb_reuse_flushes++;
            if (!wb_flush())
                return RES_ERROR;
        }
        if (!wb_put(s, buff + k * SD_SECTOR_SIZE, meta))
            return RES_ERROR;
        uint8_t *c = sc_lookup(s);
        if (c)
            memcpy(c, buff + k * SD_SECTOR_SIZE, SD_SECTOR_SIZE);
    }
    return RES_OK;
}

DRESULT disk_ioctl(BYTE pdrv, BYTE cmd, void *buff)
{
    if (pdrv != 0)
        return RES_PARERR;
    if (status & STA_NOINIT)
        return RES_NOTRDY;

    switch (cmd) {
    case CTRL_SYNC:
        // f_sync・f_close などから。ここでは書かない: VFS の 1 つの操作（rename の行き先を消してから名前を変える、
        // など）の途中のことがある。期限の来た書き出しは、VFS が操作を終えてロックを外すときにする（vfs_unlock）
        return RES_OK;
    case GET_SECTOR_SIZE:
        *(WORD *)buff = SD_SECTOR_SIZE;
        return RES_OK;
    case CTRL_TRIM: {
        // FatFs がクラスタを空きにした（remove_chain: f_unlink・f_truncate・置き換えの rename など）。
        // 範囲は [0]〜[1]（両端を含む）。SD カードには知らせない（ERASE は使わない）。まだ書いていない分を捨て、
        // 読み出しのキャッシュ・先読みも捨てる（disk_write でキャッシュに入れた、SD カードにない中身を残さない）
        const LBA_t *rt = buff;
        LBA_t first = rt[0], last = rt[1];
        if (last < first)
            return RES_OK;
        if (wb_count)
            wb_drop_range(first, last);
        freed_add(first, last);
        if (ra_count && first < ra_start + ra_count && ra_start <= last)
            ra_count = 0;
        if (last - first + 1 < SC_ENTRIES) {
            for (LBA_t s = first; s <= last; s++)
                if (sc_tag[s % SC_ENTRIES] == s + 1)
                    sc_tag[s % SC_ENTRIES] = 0;
        } else {
            for (UINT i = 0; i < SC_ENTRIES; i++)
                if (sc_tag[i] && sc_tag[i] - 1 >= first && sc_tag[i] - 1 <= last)
                    sc_tag[i] = 0;
        }
        return RES_OK;
    }
    default:
        // GET_SECTOR_COUNT などは f_mkfs 用。f_mkfs は使わない（FF_USE_MKFS = 0）
        return RES_PARERR;
    }
}
