// コンパイルのキャッシュ: run でコンパイルした結果を SD カードに保存し、ソースとヘッダーが
// 変わっていなければ、次からはコンパイルせずに読み込む（電源を切っても残る）。
//
// 置き場所: /var/cache/slimcc/<コンパイラの識別>/<キー>（2026-11-19 から。run のときだけ使う）
//   コンパイラの識別: 中のコンパイラのソースなど、コンパイラの出力に効くもののハッシュ（ビルドのときに
//     tools/compiler_id.sh が作る SLIMCC_COMPILER_ID）。コンパイラが変われば別の場所になる。今のもの以外は、
//     最初に使うときに消す。2026-11-16 まではカーネル全体のハッシュで、シェルやドライバを直しただけでも
//     アプリをすべてコンパイルし直していた。結果にカーネルの番地は入らない（つなぐのは動かすたび）
//   キー: ソースの絶対パスとコンパイルのオプションのハッシュ（同じファイルを直せば、同じ場所に書き直す）
// 中身（リトルエンディアン。文字列は長さ u32 と中身）:
//   "NOSC" u32 版、u64 コンパイラの識別、ソースの絶対パス、オプション、
//   u32 読んだファイルの数、各: 絶対パス、u64 大きさ、u64 中身のハッシュ、u32 FAT の日時（0 なら使わない）、
//   u32 調べてなかったパスの数、各: 絶対パス、
//   コンパイルした結果（slimcc_obj_save）、u64 ここまでのハッシュ
// 使えるのは、全体のハッシュ（書きかけ・壊れたものを除く）と、読んだファイルの中身のハッシュがすべて
// 一致し、調べてなかったパス（ヘッダーの検索で先に探した場所など）が今もないときだけ。
// ファイルの日時（2026-11-21 から。ユーザーと合意）: 大きさと FAT の日時が保存したときと同じなら、中身を読まずに
// 同じとみなす（再起動の後、vim の起動でソース・ヘッダー約 18MB を読み直していた）。git の「racy」の扱いと同じく、
// 保存したときに日時が今から STAMP_MARGIN 秒の内（か先）のファイルは日時を残さない（0。次も中身で確かめる）。FAT の
// 日時は 2 秒刻みなので、同じ刻みの内に同じ大きさで書き換えられると見分けられないため。残した日時より後の書き換えは、
// 時計が戻らない限り違う日時になる。時計が戻るのは、電源を切った後の起動（/etc/fake-hwclock.data の時刻は最大
// 60 秒古い）と、手で日時を戻したとき。日時が違えば今までどおり中身のハッシュで確かめる（日時だけ変わったものも使える）。
// __DATE__・__TIME__・__TIMESTAMP__ を使ったもの（slimcc_cacheable が false）は保存しない。
// 読んだファイルのハッシュの覚えは cache_dep.c、消すのと数えるのは cache_clear.c

// カーネルは -std=c23（ISO）でビルドするので、POSIX の宣言（PATH_MAX、realpath、open_memstream など）を見えるようにする
#define _DEFAULT_SOURCE
#include <limits.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>
#include "cache_int.h"
#include "../fs/vfs.h"
#include "../../build/gen/compiler_id.h"     // 中のコンパイラの識別（tools/compiler_id.sh）
#include "../kernel/fnv.h"
#include "../kernel/klog.h"

#define CACHE_ROOT      "/var/cache"
#define CACHE_VERSION   4       // 4: 読んだファイルに FAT の日時（2026-11-21）

static uint64_t fnv64_str(uint64_t h, const char *s)
{
    return fnv64(h, s, strlen(s) + 1);
}

static uint64_t get_compiler_id(void)
{
    return SLIMCC_COMPILER_ID | 1;
}

// ---- 読み込み ----

typedef struct {
    const unsigned char *p, *end;
} Reader;

static bool rd(Reader *r, void *out, size_t n)
{
    if ((size_t)(r->end - r->p) < n)
        return false;
    memcpy(out, r->p, n);
    r->p += n;
    return true;
}

static bool rd_str(Reader *r, char *out, size_t cap)
{
    uint32_t n;
    if (!rd(r, &n, 4) || n >= cap || (size_t)(r->end - r->p) < n)
        return false;
    memcpy(out, r->p, n);
    out[n] = '\0';
    r->p += n;
    return true;
}

void cache_dir(char out[CACHE_DIR_MAX])
{
    snprintf(out, CACHE_DIR_MAX, "%s/%016llx", CACHE_DIR, (unsigned long long)get_compiler_id());
}

// 頭（印・版・コンパイラの識別・ソースの絶対パス）を読む。版が違う・壊れているなら false
static bool rd_head(Reader *r, char src[PATH_MAX])
{
    char magic[4];
    uint32_t ver;
    uint64_t id;
    return rd(r, magic, 4) && !memcmp(magic, "NOSC", 4) && rd(r, &ver, 4) && ver == CACHE_VERSION && rd(r, &id, 8) &&
           id == get_compiler_id() && rd_str(r, src, PATH_MAX);
}

// キャッシュのファイル file が、どのソースのものか
bool cache_entry_source(const char *file, char src[PATH_MAX])
{
    unsigned char head[4 + 4 + 8 + 4 + PATH_MAX];
    FILE *f = fopen(file, "rb");
    if (!f)
        return false;
    size_t n = fread(head, 1, sizeof(head), f);
    fclose(f);
    Reader r = {head, head + n};
    return rd_head(&r, src);
}

static void entry_path(char *out, size_t cap, const char *abs, const char *optkey)
{
    uint64_t key = fnv64_str(fnv64_str(FNV_OFFSET, abs), optkey);
    char dir[CACHE_DIR_MAX];
    cache_dir(dir);
    snprintf(out, cap, "%s/%016llx", dir, (unsigned long long)key);
}

// 読んだファイルの 1 つ（パス・大きさ・ハッシュ・日時）を読み、今も同じなら true
static bool dep_same(Reader *r)
{
    char path[PATH_MAX];
    uint64_t size, hash, size2, hash2;
    uint32_t stamp, stamp2;
    bool ok;
    if (!rd_str(r, path, sizeof(path)) || !rd(r, &size, 8) || !rd(r, &hash, 8) || !rd(r, &stamp, 4))
        return false;
    if (dep_known(path, &size2, &hash2, &ok))
        return ok && size == size2 && hash == hash2;
    if (stamp) {
        // 大きさと日時が同じなら、中身を読まずに同じとみなし、覚える（ほかの .c も同じヘッダーを読むので、
        // 2 回目からは stat もしない。最初の版は毎回 stat して、vim の 133 個の部品で約 2 万回 VFS のロックを取り、
        // 前より遅くなった）
        unsigned gen = dep_generation();
        if (vfs_file_stamp(path, &size2, &stamp2) && size2 == size && stamp2 == stamp) {
            dep_remember(path, gen, true, size, hash);
            return true;
        }
    }
    return dep_hash(path, &size2, &hash2) && size == size2 && hash == hash2;
}

static SlimccObj *try_load(const char *file, const char *abs, const char *optkey)
{
    size_t len;
    char *buf = cache_read_all(file, &len);
    if (!buf)
        return nullptr;
    SlimccObj *obj = nullptr;
    uint64_t sum;
    if (len < 8 || (memcpy(&sum, buf + len - 8, 8), sum != fnv64(FNV_OFFSET, buf, len - 8)))
        goto out;   // 書きかけ・壊れている
    Reader r = {(const unsigned char *)buf, (const unsigned char *)buf + len - 8};
    char s[PATH_MAX];
    uint32_t ndeps, nabsent;
    if (!rd_head(&r, s) || strcmp(s, abs) || !rd_str(&r, s, sizeof(s)) || strcmp(s, optkey) || !rd(&r, &ndeps, 4))
        goto out;
    for (uint32_t i = 0; i < ndeps; i++)
        if (!dep_same(&r))
            goto out;   // ソースかヘッダーが変わった（なくなった）
    if (!rd(&r, &nabsent, 4))
        goto out;
    for (uint32_t i = 0; i < nabsent; i++) {
        uint64_t size, hash;
        if (!rd_str(&r, s, sizeof(s)) || dep_hash(s, &size, &hash))
            goto out;   // 前はなかったファイルが増えた（先に見つかるヘッダーが変わる）
    }
    obj = slimcc_obj_load_mem(r.p, (size_t)(r.end - r.p));
out:
    free(buf);
    return obj;
}

// ---- 書き込み ----

// FAT の日時（地方時の 2 秒刻み）を、比べるための秒に（1980 年からの通しの秒。TZ は使わない）
static int64_t stamp_seconds(uint32_t stamp)
{
    int y = (int)(stamp >> 25) + 1980, m = (int)(stamp >> 21 & 15), d = (int)(stamp >> 16 & 31);
    int hh = (int)(stamp >> 11 & 31), mm = (int)(stamp >> 5 & 63), ss = (int)(stamp & 31) * 2;
    // 日付 → 通しの日（Howard Hinnant の days_from_civil）
    y -= m <= 2;
    int era = (y >= 0 ? y : y - 399) / 400;
    int yoe = y - era * 400;
    int doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    int doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    int64_t days = (int64_t)era * 146097 + doe;
    return days * 86400 + hh * 3600 + mm * 60 + ss;
}

#define STAMP_MARGIN 4      // 秒（FAT の 2 秒刻みと、時刻の読み違いの分）
#define STAMP_UNSET  ((uint32_t)(2026 - 1980) << 25 | 1 << 21 | 1 << 16)   // 時計が合う前の日時（vfs.c の get_fattime）

// 保存するときの日時: 今の内容と同じ大きさで、今より STAMP_MARGIN 秒以上前の日時なら、その日時。ほかは 0（使わない）
static uint32_t stamp_to_keep(const char *path, uint64_t size)
{
    uint64_t sz;
    uint32_t st;
    if (!vfs_file_stamp(path, &sz, &st) || sz != size || !st)
        return 0;
    if (st == STAMP_UNSET)
        return 0;   // 時計が合う前に書いたもの（どれも同じ日時になるので、書き換えを見分けられない）
    if (stamp_seconds(st) + STAMP_MARGIN > stamp_seconds(vfs_now_stamp()))
        return 0;   // 書き換えたばかり（か、時計より先の日時）
    return st;
}

// SD カードの残りが少なければ保存しない（キャッシュは作り直せる。場所はユーザーのファイルのために残す。2026-12-26）
#define CACHE_KEEP_FREE (4 << 20)

static atomic_bool skipped;

static bool has_room(size_t len)
{
    struct statvfs v;
    if (statvfs("/", &v) != 0 || (uint64_t)v.f_bavail * v.f_frsize >= len + CACHE_KEEP_FREE)
        return true;
    if (!atomic_exchange(&skipped, true))
        klog_printf("cache: the SD card is nearly full; compiled programs are no longer saved\n");
    return false;
}

bool cache_skipped(void)
{
    return skipped;
}

static void put_str(FILE *f, const char *s)
{
    uint32_t n = (uint32_t)strlen(s);
    fwrite(&n, 4, 1, f);
    fwrite(s, 1, n, f);
}

static void make_dirs(const char *file)
{
    char dir[PATH_MAX];
    snprintf(dir, sizeof(dir), "%s", file);
    char *slash = strrchr(dir, '/');
    if (!slash)
        return;
    *slash = '\0';
    mkdir(CACHE_ROOT, 0755);
    mkdir(CACHE_DIR, 0755);
    mkdir(dir, 0755);
}

static void save(const char *file, const char *abs, const char *optkey, SlimccObj *obj)
{
    int n;
    const char *const *deps = slimcc_deps(&n);
    char *buf = nullptr;
    size_t len = 0;
    FILE *m = open_memstream(&buf, &len);
    if (!m)
        return;
    fwrite("NOSC", 1, 4, m);
    uint32_t ver = CACHE_VERSION;
    fwrite(&ver, 4, 1, m);
    uint64_t kid = get_compiler_id();
    fwrite(&kid, 8, 1, m);
    put_str(m, abs);
    put_str(m, optkey);
    uint32_t nd = (uint32_t)n;
    fwrite(&nd, 4, 1, m);
    bool ok = true;
    for (int i = 0; i < n && ok; i++) {
        char dabs[PATH_MAX];
        uint64_t size, hash;
        ok = realpath(deps[i], dabs) && dep_hash(dabs, &size, &hash);
        if (ok) {
            uint32_t stamp = stamp_to_keep(dabs, size);
            put_str(m, dabs);
            fwrite(&size, 8, 1, m);
            fwrite(&hash, 8, 1, m);
            fwrite(&stamp, 4, 1, m);
        }
    }
    int na;
    const char *const *absent = slimcc_absent(&na);
    uint32_t nab = (uint32_t)na;
    fwrite(&nab, 4, 1, m);
    char cwd[PATH_MAX];
    if (!getcwd(cwd, sizeof(cwd)))
        ok = false;
    for (int i = 0; i < na && ok; i++) {
        char p[PATH_MAX];
        if (absent[i][0] == '/')
            snprintf(p, sizeof(p), "%s", absent[i]);
        else
            snprintf(p, sizeof(p), "%s/%s", strcmp(cwd, "/") ? cwd : "", absent[i]);
        put_str(m, p);
    }
    ok = ok && slimcc_obj_save(obj, m);
    fclose(m);
    if (ok && has_room(len)) {
        uint64_t sum = fnv64(FNV_OFFSET, buf, len);
        char tmp[PATH_MAX + 8];
        snprintf(tmp, sizeof(tmp), "%s.tmp", file);
        make_dirs(file);
        FILE *f = fopen(tmp, "wb");
        if (f) {
            bool w = fwrite(buf, 1, len, f) == len && fwrite(&sum, 8, 1, f) == 1;
            if (fclose(f) != 0 || !w || rename(tmp, file) != 0)
                unlink(tmp);
        }
    }
    free(buf);
}

static atomic_uint_fast64_t hits, misses;

// 起動してからの、使えた回数と使えなかった回数
void cache_stats(uint64_t *h, uint64_t *m)
{
    *h = hits;
    *m = misses;
}

SlimccObj *cache_compile(const char *path, const SlimccOptions *opt, const char *optkey)
{
    char abs[PATH_MAX], file[PATH_MAX];
    if (!realpath(path, abs))
        return slimcc_compile(path, nullptr, opt);
    entry_path(file, sizeof(file), abs, optkey);
    SlimccObj *obj = try_load(file, abs, optkey);
    atomic_fetch_add(obj ? &hits : &misses, 1);
    if (obj)
        return obj;
    obj = slimcc_compile(path, nullptr, opt);
    if (obj && slimcc_cacheable())
        save(file, abs, optkey, obj);
    return obj;
}
