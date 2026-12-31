// FatFs と SD カードドライバのつなぎ（物理ドライブ 0 = SD カード）
// 出典: FatFs の documents/doc/dinit.html ほか（disk_* の仕様）
//
// SD カード（実機）は、1 回の書き込み・読み出しのコマンドごとに待ちがある（書き込みは完了まで数 ms、
// 読み出しは約 0.3ms）。イメージ（tools/mkimg.sh の 64MB の FAT32）はクラスタが 1 セクタなので、
// FatFs は 1 セクタずつ読み書きし、ファイルを閉じるたびに FAT（2 つ）とディレクトリを書く。そこで:
//   書き込み: 書き込みを遅らせる（ライトバック。ユーザーと合意、2026-11-06）。まだ書いていないセクタの表
//            （最大 4MB）にためて、同じセクタの書き直しは表の中でまとめる。書き出すのは、最初の書き込みから
//            1 秒たったとき（diskio_writeback。ファイル操作のついでと、シェルが入力を待つ間）、表がいっぱいの
//            とき、sync・fsync・reboot・poweroff のとき。期限の来た分はサービスのコアが書く
//            （2026-12-29。writeback.c の頭）。セクタ番号の順に並べ、続くものは 1 回の複数ブロックの
//            書き込みにする。電源が切れると、書き出す前の分（最大約 1 秒）は失われる。
//            アプリの終わりには待たない（2026-12-03。Linux と同じ。前はアプリの終わりにすべて書き出していて、
//            mi で保存して終わるのに 0.6〜1.4 秒かかった）。
//            消したファイル・置き換えたファイルのクラスタ（FatFs の FF_USE_TRIM の CTRL_TRIM）にあたる、
//            まだ書いていないセクタは捨てる（2026-12-03。Linux も消したファイルの汚れたページは書かない。
//            mi の回復用のファイル・保存の一時ファイルなど）
//   読み出し: 順に読むときの先読みと、飛び飛びの 1 セクタ（FAT・ディレクトリ）のキャッシュ。
//            まだ書いていないセクタは、表の中身を返す（読んだものの上に重ねる）。
//            ファイルの中身は、読んだ所を 32MB まで覚える（blockcache.c。2026-12-27）
// FatFs を呼ぶのは VFS だけで、VFS のロックの中なので、ここはロックを取らない

#include "writeback.h"
#include "ff.h"
#include "diskio.h"
#include <string.h>
#include "sd.h"
#include "diskio_int.h"

static DSTATUS status = STA_NOINIT;

// 1 セクタずつの飛び飛びの読み出し（FAT・ディレクトリ）を覚えておく（2MB）。書き込みでは中身を新しくする。
// セクタ番号を混ぜて組を決め、組の中の 8 つのどこかに置く（2026-12-29）。前は「番号 % 4096」の 1 か所だけで、1 クラスタが
// 64 セクタの SD カードではフォルダの頭が 64 か所に集まり、2 つのフォルダを行き来するたびに追い出し合って、カードから
// 読み直していた。混ぜ方は偏りの出にくいものを: 定数を掛けるだけでは、等間隔に並んだクラスタが同じ組に重なった
#define SC_ENTRIES  4096
#define SC_WAYS     8
#define SC_SETS     (SC_ENTRIES / SC_WAYS)
static uint8_t sc_data[SC_ENTRIES][SD_SECTOR_SIZE];
static LBA_t sc_tag[SC_ENTRIES];    // セクタ番号 + 1（0 は空き）
static uint8_t sc_next[SC_SETS];    // 組の中で、次に入れ替える所
static DRESULT read_media2(BYTE *buff, LBA_t sector, UINT count, bool sequential);

// 組の頭の番号
static UINT sc_set(LBA_t sector)
{
    uint32_t h = (uint32_t)sector;      // MurmurHash3 の fmix32
    h = (h ^ h >> 16) * 0x85ebca6bu;
    h = (h ^ h >> 13) * 0xc2b2ae35u;
    return (h ^ h >> 16) % SC_SETS * SC_WAYS;
}

uint8_t *sc_lookup(LBA_t sector)
{
    UINT i = sc_set(sector);
    for (UINT k = 0; k < SC_WAYS; k++)
        if (sc_tag[i + k] == sector + 1)
            return sc_data[i + k];
    return nullptr;
}

static void sc_insert(LBA_t sector, const BYTE *data)
{
    uint8_t *c = sc_lookup(sector);
    if (!c) {
        UINT i = sc_set(sector), k = sc_next[i / SC_WAYS]++ % SC_WAYS;
        sc_tag[i + k] = sector + 1;
        c = sc_data[i + k];
    }
    memcpy(c, data, SD_SECTOR_SIZE);
}

FATFS *diskio_vol;                      // 区画の配置（diskio_set_volume。なければ順番を考えずに書く）

void diskio_set_volume(void *fs)
{
    diskio_vol = fs;
}

FRESULT diskio_open_file(FIL *fil, const TCHAR *path, BYTE mode)
{
    // FA_CREATE_ALWAYS は、消した中身の場所を次に使う場所（last_clst）にする（ff.c の「Reuse the cluster hole」）。
    // そのまま書くと、disk_write が使い直しの前の書き出しをするので、上書きのたびに SD カードを待つ。元に戻して、
    // 新しい場所に書く（空きが 1 周するまで使い直さない）
    DWORD next = diskio_vol ? diskio_vol->last_clst : 0;
    FRESULT r = f_open(fil, path, mode);
    if (r == FR_OK && diskio_vol && (mode & FA_CREATE_ALWAYS))
        diskio_vol->last_clst = next;
    return r;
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

static bool no_cache;
static bool from_card;          // read_media が、頼まれた所をそのまま SD カードから読んだ

void diskio_no_cache(bool on)
{
    no_cache = on;
}

void diskio_cache_drop(void)
{
    bc_drop_all();
}

size_t diskio_cache_size(uint64_t *hit_sectors)
{
    return bc_size(hit_sectors);
}

void diskio_discard(void)
{
    bc_drop_all();
    wb_reset();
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
    if (bc_read(buff, sector, count))
        return RES_OK;
    if (!sequential || count >= RA_MAX) {
        from_card = true;
        return sd_read(sector, count, buff) ? RES_OK : RES_ERROR;
    }
    UINT n = ra_window < count ? count : ra_window;
    ra_window = ra_window * 2 > RA_MAX ? RA_MAX : ra_window * 2;
    // 区画の終わりを越えて先読みしない: カードが断り、4 回のやり直しで 2 秒止まる（2026-12-31。新しい中身は前から順に
    // 空きへ書いていくので、使い続けたカードで、ファイルが最後のクラスタまで来て起きた）
    LBA_t end = diskio_vol ? diskio_vol->database + (LBA_t)(diskio_vol->n_fatent - 2) * diskio_vol->csize : 0;
    if (sector < end && n > end - sector)
        n = end - sector < count ? count : (UINT)(end - sector);
    if (!sd_read(sector, n, ra_buf)) {
        ra_count = 0;
        from_card = true;
        return sd_read(sector, count, buff) ? RES_OK : RES_ERROR;  // 末尾を越えたときなど
    }
    // 先読みした中に、まだ書いていないセクタがあれば、その中身にしておく。読むたびに重ねるだけでは足りない:
    // 書き出した後は「まだ書いていない」印が消えるので、先読みに残った古い中身を返してしまう
    // （ビルドで書いたばかりの .o を読み直すときに起き、libc.a に古い中身が入った）
    for (UINT k = 0; k < n && wb_total(); k++) {
        uint8_t *w = wb_lookup(sector + k);
        if (w)
            memcpy(ra_buf + k * SD_SECTOR_SIZE, w, SD_SECTOR_SIZE);
    }
    ra_start = sector;
    ra_count = n;
    if (!no_cache)
        bc_put(sector, n, ra_buf, count > 1 || !diskio_vol || buff != diskio_vol->win);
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
    // 全部がまだ書いていないものなら、SD カードは読まない（書いたばかりの小さなファイルを読むとき。2026-12-29）
    if (count > 1 && count <= wb_total()) {
        UINT k = 0;
        while (k < count && (w = wb_lookup(sector + k))) {
            memcpy(buff + k * SD_SECTOR_SIZE, w, SD_SECTOR_SIZE);
            k++;
        }
        if (k == count)
            return RES_OK;
    }
    from_card = false;
    DRESULT r = read_media(buff, sector, count, sequential);
    if (r != RES_OK)
        return r;
    // まだ書いていないセクタを、読んだものの上に重ねる（先読み・キャッシュの中身は古いことがある）
    for (UINT k = 0; k < count && wb_total(); k++) {
        w = wb_lookup(sector + k);
        if (w)
            memcpy(buff + k * SD_SECTOR_SIZE, w, SD_SECTOR_SIZE);
    }
    // 覚えるのは、重ねた後の中身（書き出した後は重ねる印が消えるので、読んだままの中身を覚えると古くなる）。
    // FatFs の窓（FAT・フォルダの 1 セクタ）は上のセクタのキャッシュに任せる
    if (from_card && !no_cache)
        bc_put(sector, count, buff, count > 1 || !diskio_vol || buff != diskio_vol->win);
    return RES_OK;
}

DRESULT disk_write(BYTE pdrv, const BYTE *buff, LBA_t sector, UINT count)
{
    if (pdrv != 0 || count == 0)
        return RES_PARERR;
    if (status & STA_NOINIT)
        return RES_NOTRDY;
    ra_invalidate(sector, count);
    bool meta = diskio_vol && buff == diskio_vol->win;
    for (UINT k = 0; k < count; k++) {
        LBA_t s = sector + k;
        // 前の書き出しの後で空いたクラスタを使い直すなら、先に書き出す（カードのフォルダが古いファイルとして
        // まだ指しているかもしれない。rename で置き換えた古い中身を、新しい中身で上書きしないように）
        if (freed_any() && !diskio_is_fat(s) && freed_since_flush(s))
            wb_rotate();        // 今までの分を先の表に回せば、これはその後に書かれる
        if (!wb_put(s, buff + k * SD_SECTOR_SIZE, meta))
            return RES_ERROR;
        // FAT・フォルダ（FatFs の窓）は、なければ入れる（書き出した後に、カードから読み直さないように）
        if (meta || sc_lookup(s))
            sc_insert(s, buff + k * SD_SECTOR_SIZE);
        bc_put(s, 1, buff + k * SD_SECTOR_SIZE, false);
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
        wb_drop_range(first, last);
        freed_add(first, last);
        bc_drop(first, last);
        if (ra_count && first < ra_start + ra_count && ra_start <= last)
            ra_count = 0;
        if (last - first + 1 < SC_ENTRIES) {
            for (LBA_t s = first; s <= last; s++)
                for (UINT i = sc_set(s), k = 0; k < SC_WAYS; k++)
                    if (sc_tag[i + k] == s + 1)
                        sc_tag[i + k] = 0;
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
