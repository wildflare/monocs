// Quake（quakegeneric）を端末につなぐ: 始め、時計、ファイル、画面、キー、マウス。Monocs でも Linux でも同じソースで動く。
// quakegeneric の sys_null.c・vid_null.c・quakegeneric.c の代わり
#include <errno.h>
#include <limits.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef __linux__
#include <sys/mman.h>
#endif
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include "quakedef.h"
#include "d_local.h"
#include "quakegeneric.h"
#include "gameterm.h"

qboolean isDedicated;
static char data_dir[PATH_MAX], home_dir[PATH_MAX];     // ゲームのデータと、設定・セーブを置く所
static FILE *log_to;                                    // Quake の文（QUAKE_LOG=ファイル。なければ捨てる）

// ---- 文と終わり ----

static char result[128];

void Sys_Error(char *error, ...)
{
    va_list ap;
    gt_close();
    fprintf(stderr, "quake: ");
    va_start(ap, error);
    vfprintf(stderr, error, ap);
    va_end(ap);
    fputc('\n', stderr);
    exit(1);
}

void Sys_Printf(char *fmt, ...)
{
    char line[4096];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    if (strstr(line, " frames ") && strstr(line, " fps\n"))     // +timedemo の結果: 終わるときに出す
        snprintf(result, sizeof result, "%s", line);
    if (!log_to)
        return;
    fputs(line, log_to);
    fflush(log_to);
}

void Sys_Quit(void)
{
    gt_close();
    exit(0);
}

static void quit(void)              // Ctrl-C: 設定を保存して終わる
{
    Host_Shutdown();
    Sys_Quit();
}

// ---- 時計 ----

double Sys_FloatTime(void)
{
    static time_t start;
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    if (!start)
        start = t.tv_sec;
    return t.tv_sec - start + t.tv_nsec / 1e9;
}

void Sys_Sleep(void) {}
void Sys_HighFPPrecision(void) {}
void Sys_LowFPPrecision(void) {}
void Sys_MakeCodeWriteable(unsigned long start, unsigned long length) { (void)start, (void)length; }
char *Sys_ConsoleInput(void) { return NULL; }

// ---- ファイル ----

static FILE *files[32];

static int new_handle(FILE *f)
{
    for (int i = 1; i < 32; i++)
        if (!files[i]) {
            files[i] = f;
            return i;
        }
    Sys_Error("too many open files");
    return -1;
}

int Sys_FileOpenRead(char *path, int *handle)
{
    struct stat st;
    FILE *f = fopen(path, "rb");
    *handle = -1;
    if (!f || fstat(fileno(f), &st) != 0)
        return -1;
    *handle = new_handle(f);
    return st.st_size;
}

int Sys_FileOpenWrite(char *path)
{
    FILE *f = fopen(path, "wb");
    if (!f)
        Sys_Error("%s: %s", path, strerror(errno));
    return new_handle(f);
}

void Sys_FileClose(int h)
{
    fclose(files[h]);
    files[h] = NULL;
}

void Sys_FileSeek(int h, int position) { fseek(files[h], position, SEEK_SET); }
int Sys_FileRead(int h, void *to, int count) { return fread(to, 1, count, files[h]); }
int Sys_FileWrite(int h, void *from, int count) { return fwrite(from, 1, count, files[h]); }
int Sys_FileTime(char *path) { return access(path, F_OK) == 0 ? 1 : -1; }
void Sys_mkdir(char *path) { mkdir(path, 0755); }

// ---- 画面 ----

viddef_t vid;
static uint32_t palette[256];
static int width = 320, height = 240;

static void set_palette(unsigned char *p)
{
    for (int i = 0; i < 256; i++)
        palette[i] = p[i * 3] | p[i * 3 + 1] << 8 | p[i * 3 + 2] << 16;
}

void VID_SetPalette(unsigned char *p) { set_palette(p); }
void VID_ShiftPalette(unsigned char *p) { set_palette(p); }

static qboolean relative;               // -relative: 動かした分だけ向きを変え、真ん中を狙う（ふつうのゲームと同じ形）
static int fixed_width;                 // -width で決めた横の点の数（0 なら窓に合わせる）

static void want_size(int *w, int *h)
{
    *w = fixed_width ? fixed_width : 320, *h = *w * 3 / 4;
    if (!fixed_width)
        gt_best(320, w, h, "QUAKE_SCALE");
    *h = *h > MAXHEIGHT ? MAXHEIGHT : *h;
}

static void set_size(int w, int h)
{
    static void *cache;
    if (cache)
        D_FlushCaches();
    free(vid.buffer), free(d_pzbuffer), free(cache);
    width = w, height = h;
    vid.width = vid.conwidth = vid.rowbytes = vid.conrowbytes = width;
    vid.height = vid.conheight = height;
    vid.aspect = (float)height / width * (320.0 / 240.0);
    vid.buffer = vid.conbuffer = calloc(width, height);
    d_pzbuffer = calloc(width * sizeof(short), height);
    int size = D_SurfaceCacheForRes(width, height);
    cache = malloc(size);
    if (!vid.buffer || !d_pzbuffer || !cache)
        Sys_Error("out of memory");
    D_InitCaches(cache, size);
    vid.recalc_refdef = 1;
}

void VID_Init(unsigned char *p)
{
    int i = COM_CheckParm("-width"), w, h;
    relative = COM_CheckParm("-relative") != 0;
    if (i && i < com_argc - 1) {        // 4:3 のまま、細かくできる
        w = atoi(com_argv[i + 1]) / 8 * 8;
        fixed_width = w < 320 ? 320 : w > 1280 ? 1280 : w;
    }
    vid.maxwarpwidth = WARP_WIDTH;
    vid.maxwarpheight = WARP_HEIGHT;
    vid.numpages = 1;
    vid.colormap = host_colormap;
    vid.fullbright = 256 - LittleLong(*((int *)vid.colormap + 2048));
    want_size(&w, &h);
    set_size(w, h);
    set_palette(p);
}

void VID_Shutdown(void) {}

// 試験用（QUAKE_FRAMES=ファイル）: 1 コマごとに、面の名前と、自分の位置・向き・体力・弾と、撃つ向きを書く
static void log_frame(const char *to)
{
    static FILE *out;
    if (cls.state != ca_connected || cls.signon != SIGNONS || (!out && !(out = fopen(to, "w"))))
        return;
    const float *p = cl_entities[cl.viewentity].origin;
    fprintf(out, "%s %d %.2f %.2f %.2f %.2f %.2f %d %d %.2f %.2f\n", cl.worldmodel ? cl.worldmodel->name : "-", cls.demoplayback, p[0], p[1],
            p[2], cl.viewangles[YAW], cl.viewangles[PITCH], cl.stats[STAT_HEALTH], cl.stats[STAT_AMMO],
            sv.active ? svs.clients->edict->v.v_angle[YAW] : 0, sv.active ? svs.clients->edict->v.v_angle[PITCH] : 0);
    fflush(out);
}

void VID_Update(vrect_t *rects)
{
    static const char *log = "";
    (void)rects;
    if (log && !*log)
        log = getenv("QUAKE_FRAMES");
    if (log)
        log_frame(log);
    if (!cls.timedemo || gt_tty())
        gt_show(vid.buffer, width, height, palette, "QUAKE_SCALE");
    int w, h;                           // 窓の大きさが変わったら、計算する大きさも合わせる
    want_size(&w, &h);
    if (w != width || h != height)
        set_size(w, h);
}

void D_BeginDirectRect(int x, int y, byte *p, int w, int h) { (void)x, (void)y, (void)p, (void)w, (void)h; }
void D_EndDirectRect(int x, int y, int w, int h) { (void)x, (void)y, (void)w, (void)h; }

// ---- キー・マウス ----

static void quake_keys(int key, int out[2])
{
    static const struct { short from; unsigned char to; } map[] = {
        {256, K_ESCAPE}, {257, K_ENTER}, {258, K_TAB}, {259, K_BACKSPACE}, {260, K_INS}, {261, K_DEL}, {262, K_RIGHTARROW},
        {263, K_LEFTARROW}, {264, K_DOWNARROW}, {265, K_UPARROW}, {266, K_PGUP}, {267, K_PGDN}, {268, K_HOME}, {269, K_END},
        {340, K_SHIFT}, {344, K_SHIFT}, {341, K_CTRL}, {345, K_CTRL}, {342, K_ALT}, {346, K_ALT}};
    if (key >= 290 && key < 302)
        out[0] = K_F1 + key - 290;
    else if (key >= ' ' && key < 127)
        out[0] = key >= 'A' && key <= 'Z' ? key + 32 : key;
    for (unsigned i = 0; i < sizeof map / sizeof *map; i++)
        if (map[i].from == key)
            out[0] = map[i].to;
}

static GtMouse mouse;
static double mouse_x, mouse_y;

int QG_GetKey(int *down, int *key)
{
    static int held, pulse;             // 知らせたボタンと、まだ知らせていないもの
    static const struct { unsigned char bit, key; } button[] = {
        {1, K_MOUSE1}, {2, K_MOUSE2}, {4, K_MOUSE3}, {8, K_MWHEELUP}, {16, K_MWHEELDOWN}};
    if (gt_key(down, key))
        return 1;
    GtMouse m;
    if (gt_mouse(&m)) {
        mouse_x += m.dx, mouse_y += m.dy;
        pulse |= m.pulse;
        mouse = m;
    }
    int want = mouse.held | pulse;      // すばやく押して放したものも、1 度は押したことに
    for (int i = 0; i < 5; i++) {
        int bit = button[i].bit;
        if ((held & bit) != (want & bit)) {
            held ^= bit;
            *down = (held & bit) != 0;
            *key = button[i].key;
            if (*down)
                pulse &= ~bit;
            return 1;
        }
    }
    return 0;
}

// Quake はコマの始めに 1 度呼ぶ。「本当に新しいゲームを？」（SCR_ModalMessage）などでは、y か n が来るまでこれだけを呼び続けるので、
// キーはここでも渡す。続けて渡すと 2 つ目からメニューに行ってしまうので、1 度に 1 つ。質問の絵も、送れるようになってから出す
static int frames;

void Sys_SendKeyEvents(void)
{
    static int seen = -1;
    int down, key;
    if (seen == frames) {               // 同じコマで 2 度目: 待っている
        gt_show(vid.buffer, width, height, palette, "QUAKE_SCALE");
        nanosleep(&(struct timespec){0, 10000000}, NULL);
    }
    seen = frames;
    if (QG_GetKey(&down, &key))
        Key_Event(key, down);
}

extern cvar_t cl_crossx, cl_crossy;
extern vrect_t scr_vrect;

// 矢印の場所の、見えている所の真ん中からのずれ（点）
static qboolean aim_at(double *x, double *y)
{
    if (relative || !mouse.aim || cls.demoplayback || cl.intermission || cl.stats[STAT_HEALTH] <= 0)
        return false;
    *x = mouse.x * vid.width - (scr_vrect.x + scr_vrect.width / 2.0);
    *y = mouse.y * vid.height - (scr_vrect.y + scr_vrect.height / 2.0);
    return true;
}

void QG_GetMouseMove(int *x, int *y)
{
    // Quake は 1 につき 0.022 × sensitivity（3）度回す
    const double degree = 1 / 0.022 / 3;
    static double left_x, left_y;
    double dx, dy, soft = 1;
    if (aim_at(&dx, &dy)) {             // 矢印の場所を狙い、端のほうにあれば、そちらへ向きを変える
        left_x += gt_turn(&mouse, dx * 2 / scr_vrect.width) * 200 * host_frametime * degree;
        left_y += gt_turn(&mouse, dy * 2 / scr_vrect.height) * 90 * host_frametime * degree;
    } else {
        dx = dy = 0;
        if (relative) {                 // 絵の幅で半回転（DOOM と同じ）、端では 1 秒に 140 度
            left_x += (mouse_x * 180 + mouse.edge_x * 140 * host_frametime) * degree;
            left_y += (mouse_y * 180 + mouse.edge_y * 70 * host_frametime) * degree;
            soft = 0.5;                 // 半分ずつ（ます単位で届く端末でも、なめらかに）
        }
    }
    cl_crossx.value = dx - 4, cl_crossy.value = dy - 4;     // 照準の「+」（8 × 8 点）の真ん中を、狙う所に
    mouse_x = mouse_y = 0;
    *x = (int)lround(left_x * soft);
    *y = (int)lround(left_y * soft);
    left_x -= *x;
    left_y -= *y;
}

// サーバーに送る向き（cl_input.c の CL_SendMove から）: 矢印の場所を狙う向きにする。歩く向きは、見ている向きのまま
void q_aim(float *angles, usercmd_t *cmd)
{
    double x, y;
    vec3_t f, r, u, v;
    VectorCopy(cl.viewangles, angles);
    if (!aim_at(&x, &y))
        return;
    x *= tan(r_refdef.fov_x * M_PI / 360) * 2 / scr_vrect.width;
    y *= tan(r_refdef.fov_y * M_PI / 360) * 2 / scr_vrect.height;
    AngleVectors(cl.viewangles, f, r, u);
    for (int i = 0; i < 3; i++)
        v[i] = f[i] + r[i] * x - u[i] * y;
    // 弾は目より低い所から出るので、目から見た先の壁の 1 点へ向ける（向きだけ合わせると、下にずれる）
    vec3_t far, gun;
    trace_t hit = {.fraction = 1};
    VectorMA(r_refdef.vieworg, 4096, v, far);
    VectorCopy(far, hit.endpos);
    SV_RecursiveHullCheck(cl.worldmodel->hulls, 0, 0, 1, r_refdef.vieworg, far, &hit);
    VectorCopy(cl_entities[cl.viewentity].origin, gun);
    gun[2] += 15;
    VectorSubtract(hit.endpos, r_refdef.vieworg, far);
    if (Length(far) > 40)                   // 目の前の壁では、大きく向きが変わってしまう
        VectorSubtract(hit.endpos, gun, v);
    angles[YAW] = atan2(v[1], v[0]) * 180 / M_PI;
    angles[PITCH] = -atan2(v[2], hypot(v[0], v[1])) * 180 / M_PI;
    double d = (angles[YAW] - cl.viewangles[YAW]) * M_PI / 180, forward = cmd->forwardmove, side = cmd->sidemove;
    cmd->forwardmove = forward * cos(d) - side * sin(d);
    cmd->sidemove = forward * sin(d) + side * cos(d);
}

void QG_GetJoyAxes(float *axes) { memset(axes, 0, sizeof(float) * QUAKEGENERIC_JOY_MAX_AXES); }

// ---- 始め ----

static bool has_data(const char *dir)
{
    char p[PATH_MAX];
    snprintf(p, sizeof p, "%s/id1/pak0.pak", dir);
    return access(p, R_OK) == 0;
}

static void find_dirs(void)
{
    const char *home = getenv("HOME"), *e = getenv("QUAKEDIR");
    char apps[PATH_MAX];
    home = home ? home : "/root";
    snprintf(apps, sizeof apps, "%s/apps/quake", home);
    const char *dirs[] = {e, ".", apps, "/usr/share/games/quake"};
    for (int i = 0; i < 4 && !data_dir[0]; i++)
        if (dirs[i] && has_data(dirs[i]) && !realpath(dirs[i], data_dir))
            data_dir[0] = '\0';
    if (!data_dir[0]) {
        fprintf(stderr, "quake: no game data (put id1/pak0.pak in ~/apps/quake, or set QUAKEDIR)\n");
        exit(1);
    }
    snprintf(home_dir, sizeof home_dir, "%s/.local/share/quake", home);
    for (char *p = home_dir + 1; (p = strchr(p, '/')); p++) {
        *p = '\0';
        mkdir(home_dir, 0755);
        *p = '/';
    }
    mkdir(home_dir, 0755);
}

// 設定・セーブを読み書きするフォルダ（COM_InitFilesystem から。tools/port/quake.sh が足す）
char *q_home(void) { return home_dir; }

// 初めての設定: 矢印キーでも動けるように（LibreQuake の始めの設定では、矢印はゲームパッド用）、F と Ctrl で撃つ
static void first_config(void)
{
    char p[PATH_MAX + 16];
    snprintf(p, sizeof p, "%s/config.cfg", home_dir);
    FILE *f = access(p, F_OK) == 0 ? NULL : fopen(p, "w");
    if (!f)
        return;
    fputs("bind UPARROW +forward\nbind DOWNARROW +back\nbind LEFTARROW +left\nbind RIGHTARROW +right\n"
          "bind f +attack\nbind CTRL +attack\nbind ENTER +jump\nsensitivity 3\n", f);
    fclose(f);
}

// ゲームのメモリ。Quake は文字列を、この中のある番地からの差（32 ビット）で持つので、プログラムの変数と 2GB より離れない所に置く
// （Monocs のメモリはどこも近い。Linux は、位置の決まった実行ファイル（-no-pie）にして、低い番地に）
static void *low_memory(size_t size)
{
#ifdef __linux__
    // 空いている低い番地を探す（ヒープの始まりが毎回変わるので、1 か所に決めるとぶつかることがある）
    for (uintptr_t at = 0x10000000; at < 0x70000000; at += size) {
        void *p = mmap((void *)at, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (p == (void *)at)
            return p;
        if (p != MAP_FAILED)
            munmap(p, size);
    }
    return NULL;
#else
    return malloc(size);
#endif
}

int main(int argc, char **argv)
{
    static quakeparms_t parms;
    const char *e = getenv("QUAKE_LOG");
    log_to = e ? fopen(e, "w") : NULL;
    find_dirs();
    first_config();
    gt_keys(quake_keys, quit);
    COM_InitArgv(argc, argv);
    parms.basedir = data_dir;
    parms.argc = com_argc;
    parms.argv = com_argv;
    parms.memsize = 64 << 20;
    parms.membase = low_memory(parms.memsize);
    if (!parms.membase)
        Sys_Error("out of memory");
    Host_Init(&parms);
    for (double last = Sys_FloatTime() - 0.1;;) {
        double now = Sys_FloatTime(), wait = 1.0 / 72 - (now - last);
        if (!cls.timedemo && wait > 0.0002) {       // Quake は 1/72 秒より細かくは動かない。その間は休む
            nanosleep(&(struct timespec){0, (long)(wait * 1e9)}, NULL);
            continue;
        }
        frames++;
        Host_Frame(now - last);
        last = now;
        if (result[0]) {                            // quake +timedemo demo1: 速さを出して終わる
            gt_close();
            printf("%s", result);
            Sys_Quit();
        }
    }
}
