// doomgeneric（GPLv2 の DOOM のソース）が求める関数。Monocs でも Linux でも同じソースで動く
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include "doomgeneric.h"
#include "doomstat.h"
#include "doomtype.h"
#include "d_event.h"
#include "i_sound.h"
#include "i_system.h"
#include "i_video.h"
#include "m_argv.h"
#include "m_controls.h"
#include "m_misc.h"
#include "r_state.h"
#include "w_wad.h"
#include "z_zone.h"
#include "gameterm.h"
#include "dg.h"

void DG_Init(void) {}

void DG_SetWindowTitle(const char *title) { (void)title; }

uint32_t DG_GetTicksMs(void)
{
    static struct timespec start;
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    if (!start.tv_sec && !start.tv_nsec)
        start = t;
    return (t.tv_sec - start.tv_sec) * 1000 + (t.tv_nsec - start.tv_nsec) / 1000000;
}

void DG_SleepMs(uint32_t ms)
{
    struct timespec t = {ms / 1000, ms % 1000 * 1000000};
    nanosleep(&t, NULL);
}

static int is_relative(void)            // -relative: 動かした分だけ向きを変え、真ん中を撃つ（元の DOOM と同じ）
{
    static int v = -1;
    return v < 0 ? v = M_CheckParm("-relative") > 0 : v;
}

static angle_t last_aim;                // 試験用

// 撃つ向きの、見ている向きからのずれ（p_user.c の P_PlayerThink から。tools/port/doom.sh が足す）: マウスの矢印の場所
angle_t dgd_aim(player_t *player)
{
    if (is_relative() || demoplayback || netgame || player != &players[consoleplayer])
        return 0;
    double x = dgt_aim() * SCREENWIDTH / scaledviewwidth;       // 見えている幅の端が 45 度
    return last_aim = (angle_t)(int)(-atan(x) / M_PI * 2147483648.0);
}

// ゲームの 1 コマごとに、0 を返すまで呼ばれる（i_input.c の I_GetEvent）。最後にマウスの動きも渡す
int DG_GetKey(int *pressed, unsigned char *key)
{
    if (dgt_key(pressed, key))
        return 1;
    event_t e = {.type = ev_mouse};
    if (dgt_mouse(menuactive, is_relative(), mousebstrafe == 1, &e.data1, &e.data2, &e.data3)) {
        // 元の DOOM と同じ: 前後の動きで歩く、右を押している間は横歩き、右をすばやく 2 回で「使う」、中で前へ。
        // -modern なら、前後には歩かず、右で「使う」。ホイールは、どちらも武器（元にはない）。設定のファイルで
        // ほかのボタンに変えてあれば、そのまま
        static int modern = -1;
        if (modern < 0)
            modern = M_CheckParm("-modern") > 0;
        if (modern && mousebstrafe == 1 && mousebuse == -1)
            mousebstrafe = -1, mousebuse = 1;
        else if (!modern && mousebstrafe == -1 && mousebuse == 1)
            mousebstrafe = 1, mousebuse = -1;
        if (mousebprevweapon == -1 && mousebnextweapon == -1)
            mousebprevweapon = 3, mousebnextweapon = 4;
        if (menuactive)
            e.data2 = 0;                // 上下で選ぶ。左右は、つまみが動いてしまう
        else if (modern)
            e.data3 = 0;
        D_PostEvent(&e);
    }
    return 0;
}

// 試験用（DOOM_FRAMES=ファイル）: 1 コマごとに、ゲームの状態（乱数の番号と、自分の位置・向き・体力）と、絵の指紋を書く。
// 絵は下の帯を除く（顔は、時計で変わる乱数を使う）。壁の模様をはみ出して読む DOOM の癖で、まれに 1 点だけ違うことがある
static void log_frame(void)
{
    extern int prndindex;
    static int last = -1;
    static FILE *out;
    if (gametic == last || gamestate != GS_LEVEL || leveltime < 40)     // 面が変わるときの溶ける絵も、時計で動く
        return;
    if (!out && !(out = fopen(getenv("DOOM_FRAMES"), "w")))
        return;
    last = gametic;
    uint32_t h = 2166136261u;
    for (int i = 0; i < SCREENWIDTH * (SCREENHEIGHT - 32); i++)
        h = (h ^ I_VideoBuffer[i]) * 16777619u;
    const player_t *p = &players[consoleplayer];
    fprintf(out, "%d %d %x %x %x %x %d %08x %x\n", gametic, prndindex, p->mo->x, p->mo->y, p->mo->z, p->mo->angle, p->health, h, last_aim);
    fflush(out);
}

void DG_DrawFrame(void)
{
    static uint32_t palette[256];
    static int logging = -1;
    if (logging < 0)
        logging = getenv("DOOM_FRAMES") != NULL;
    if (logging)
        log_frame();
    for (int i = 0; i < 256; i++)
        palette[i] = colors[i].r | colors[i].g << 8 | colors[i].b << 16;
    dgt_show(I_VideoBuffer, palette);
}

void dgd_quit(void)
{
    I_Quit();
    exit(0);
}

// 文を出す前に端末を戻す（i_system.c の I_Error から。tools/port/doom.sh が足す）
void DG_Restore(void)
{
    gt_close();
    if (getenv("DOOM_STAT"))
        fprintf(stderr, "%d pictures sent\n", gt_shown);
}

// ---- 音: 効果音のうち、昔の PC の内蔵スピーカー用のもの（WAD の DP…。1/140 秒ごとの音の高さ）を、端末の鳴らす音に直す ----

int use_libsamplerate;
float libsamplerate_scale;

static GtNote notes[3];
static int playing_priority, playing_channel;

static boolean snd_init(boolean prefix) { (void)prefix; return gt_tty() || isatty(1); }
static void nothing(void) {}

static int snd_lump(sfxinfo_t *s)
{
    char name[16];
    if (s->link)
        s = s->link;
    snprintf(name, sizeof name, "dp%s", s->name);
    return W_CheckNumForName(name);
}

static int snd_start(sfxinfo_t *s, int channel, int vol, int sep)
{
    (void)sep;
    int lump = snd_lump(s), len;
    if (lump < 0 || vol < 40 || W_LumpLength(lump) < 5)
        return -1;
    if (gt_playing() && s->priority > playing_priority)     // 数の小さいほうが大事
        return -1;
    const byte *p = W_CacheLumpNum(lump, PU_STATIC);
    len = p[2] | p[3] << 8;
    if (len > W_LumpLength(lump) - 4)
        len = W_LumpLength(lump) - 4;
    // Windows Terminal は鳴っている間は絵を出さないので、始め・中ほど・終わりの高さの 3 つまで（高さが変わらない所は省く）
    int n = 0, used = len < 70 ? len : 70;                          // 始めの半秒から
    for (int k = 0; k < 3; k++) {
        int from = used * k / 3, to = used * (k + 1) / 3, tone = 0, note = 0;
        for (int i = from; i < to; i++)                             // この間の、いちばん高い音
            if (p[4 + i] > tone)
                tone = p[4 + i];
        if (!tone)
            continue;
        note = 53 + (tone - 1) / 2 - 71;            // 1 が F3（175Hz）で、2 つで半音。C5 = 1
        while (note < 1)
            note += 12;
        while (note > 25)
            note -= 12;
        if (!n || abs(note - notes[n - 1].note) >= 2)
            notes[n++] = (GtNote){note, 1 + vol * 6 / 127};
    }
    gt_play(notes, n, 1 / 16.0);
    playing_priority = s->priority;
    playing_channel = channel;
    return channel;
}

static void snd_stop(int channel)
{
    if (playing_channel == channel)
        gt_quiet();
}

static boolean snd_playing(int channel)
{
    return gt_playing() && playing_channel == channel;
}

static void snd_params(int channel, int vol, int sep) { (void)channel, (void)vol, (void)sep; }
static void snd_cache(sfxinfo_t *s, int n) { (void)s, (void)n; }

static snddevice_t devices[] = {SNDDEVICE_SB, SNDDEVICE_PAS, SNDDEVICE_GUS, SNDDEVICE_PCSPEAKER};
sound_module_t DG_sound_module = {
    devices, 4, snd_init, nothing, snd_lump, gt_sound, snd_params, snd_start, snd_stop, snd_playing, snd_cache};

static boolean mus_init(void) { return true; }          // 曲はない（一度に 1 音なので、効果音に使う）
static void mus_volume(int v) { (void)v; }
static void *mus_register(void *d, int n) { (void)n; return d; }
static void mus_handle(void *h) { (void)h; }
static void mus_play(void *h, boolean loop) { (void)h, (void)loop; }
static boolean mus_playing(void) { return false; }
music_module_t DG_music_module = {
    devices, 4, mus_init, nothing, mus_volume, nothing, nothing, mus_register, mus_handle, mus_play, nothing, mus_playing, nothing};

// ---- 始め: ゲームのデータ（WAD）を探し、設定とセーブを置くフォルダに移る ----

static char *find_wad(void)
{
    static const char *const names[] = {"doom.wad", "doom2.wad", "doom1.wad", "freedoom1.wad", "freedoom2.wad"};
    static char path[PATH_MAX];
    const char *home = getenv("HOME"), *e = getenv("DOOMWADDIR");
    char apps[PATH_MAX];
    snprintf(apps, sizeof apps, "%s/apps/doom", home ? home : "/root");
    const char *dirs[] = {e, ".", apps, "/usr/share/games/doom"};
    for (int d = 0; d < 4; d++)
        for (int i = 0; dirs[d] && i < 5; i++) {
            char p[PATH_MAX];
            snprintf(p, sizeof p, "%s/%s", dirs[d], names[i]);
            if (access(p, R_OK) == 0 && realpath(p, path))
                return path;
        }
    return NULL;
}

int main(int argc, char **argv)
{
    char **args = calloc(argc + 4, sizeof *args), *wad;
    int n = 0;
    boolean has_wad = false;
    for (int i = 0; i < argc; i++) {
        char full[PATH_MAX];
        has_wad |= !strcmp(argv[i], "-iwad");
        // フォルダを移るので、ファイルの引数は絶対パスに
        args[n++] = i > 0 && argv[i][0] != '-' && access(argv[i], F_OK) == 0 && realpath(argv[i], full) ? strdup(full) : argv[i];
    }
    if (!has_wad) {
        if (!(wad = find_wad())) {
            fprintf(stderr, "doom: no WAD file (put doom1.wad or freedoom1.wad in ~/apps/doom, or use -iwad FILE)\n");
            return 1;
        }
        args[n++] = "-iwad";
        args[n++] = wad;
    }
    args[n++] = "-nogui";                   // 誤りを知らせる窓（zenity）を探さない
    const char *home = getenv("HOME");
    char dir[PATH_MAX];
    snprintf(dir, sizeof dir, "%s/.local/share/doom", home ? home : "/root");
    for (char *p = dir + 1; (p = strchr(p, '/')); p++) {
        *p = '\0';
        mkdir(dir, 0755);
        *p = '/';
    }
    mkdir(dir, 0755);
    if (chdir(dir) != 0)
        perror(dir);
    doomgeneric_Create(n, args);
    for (;;)
        doomgeneric_Tick();
}
