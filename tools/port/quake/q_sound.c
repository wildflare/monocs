// Quake の音: 効果音（WAV）の高さと強さを読み取り、端末の簡単な音（gameterm の gt_play）に直して鳴らす。snd_null.c の代わり。
// Windows Terminal は鳴っている間は絵を出さないので、最小限に: 1 つの効果音は 1/32 秒の音を 1 つか 2 つ（始めと終わりの高さ）、
// 鳴らすのは自分の出した音と、近くの大きな音だけ。ずっと鳴り続ける音（水・風など）は鳴らさない
#include <math.h>
#include "quakedef.h"
#include "gameterm.h"

cvar_t bgmvolume = {"bgmvolume", "1", true};
cvar_t volume = {"volume", "0.7", true};

enum { SOUNDS = 512, NOTES = 8 };
#define STEP (1 / 16.0)

typedef struct {
    sfx_t sfx;                      // 名前（ほかの所が持つのは、ここへのポインタ）
    int n;
    GtNote note[NOTES];             // 残すのは 2 つまで。volume は、いちばん大きい所を 255 とした強さ
} Sound;

static Sound sounds[SOUNDS];
static int count;
static vec3_t ears;
static struct { GtNote note[NOTES]; float loud; int entity, channel; } now;

static int le(const byte *p, int n) { return n == 2 ? p[0] | p[1] << 8 : p[0] | p[1] << 8 | p[2] << 16 | p[3] << 24; }

// 1 つの区切り: 低い所だけにした波が 0 を横切る数から、おおよその高さ（Hz）。強さは振れ幅の平均
static double pitch(const byte *p, int n, int bytes, int rate, double *level)
{
    double low = 0, mean = 0, a = 1 - exp(-2 * M_PI * 1200 / rate);
    int cross = 0, side = 0;
    *level = 0;
    for (int i = 0; i < n; i++) {
        double v = bytes == 2 ? (short)le(p + i * 2, 2) / 32768.0 : (p[i] - 128) / 128.0;
        low += (v - low) * a;
        mean += fabs(low);
        if (fabs(low) > 0.004 && (low > 0 ? 1 : -1) != side) {
            cross += side != 0;
            side = low > 0 ? 1 : -1;
        }
    }
    *level = n ? mean / n : 0;
    return n ? cross * (double)rate / (2 * n) : 0;
}

static void convert(Sound *s, const byte *p, int size)
{
    int bytes = 0, rate = 0, channels = 1, len = 0;
    const byte *data = NULL;
    if (size < 12 || memcmp(p, "RIFF", 4) || memcmp(p + 8, "WAVE", 4))
        return;
    for (int at = 12; at + 8 <= size; ) {
        int n = le(p + at + 4, 4);
        if (n < 0 || n > size - at - 8)
            n = size - at - 8;
        if (!memcmp(p + at, "fmt ", 4) && n >= 16)
            channels = le(p + at + 10, 2), rate = le(p + at + 12, 4), bytes = le(p + at + 22, 2) / 8;
        else if (!memcmp(p + at, "data", 4) && !data)
            data = p + at + 8, len = n;
        at += 8 + n + (n & 1);
    }
    if (!data || channels != 1 || (bytes != 1 && bytes != 2) || rate < 4000 || rate > 100000)
        return;
    int samples = len / bytes, part = rate * STEP, skip = 0;
    double level[NOTES], most = 0, v;
    while (skip + rate / 100 < samples && (pitch(data + skip * bytes, rate / 100, bytes, rate, &v), v < 0.01))
        skip += rate / 100;                             // 始めの、音のない所
    for (; s->n < NOTES && skip + s->n * part + part / 4 < samples; s->n++) {
        int at = skip + s->n * part, n = samples - at < part ? samples - at : part;
        double hz = pitch(data + at * bytes, n, bytes, rate, &level[s->n]);
        // 60〜1500Hz を、端末の出せる 25 の音に広げて並べる（低い音は低く、高い音は高く聞こえるように）
        double note = 1 + 24 * log(fmax(hz, 60) / 60) / log(1500 / 60.0);
        s->note[s->n].note = note > 25 ? 25 : (int)(note + 0.5);
        most = fmax(most, level[s->n]);
    }
    for (int i = 0; i < s->n; i++)
        s->note[i].volume = most > 0 ? 255 * level[i] / most : 0;
    int first = 0, last = s->n - 1;
    while (first < last && s->note[first].volume < 150)
        first++;
    while (last > first && s->note[last].volume < 90)   // 消えかけた終わり
        last--;
    if (s->n) {
        s->note[0] = s->note[first];
        s->note[1] = s->note[last];
        s->n = abs(s->note[0].note - s->note[1].note) >= 2 ? 2 : 1;    // 高さが変わらないなら 1 つ
    }
}

sfx_t *S_PrecacheSound(char *name)
{
    if (COM_CheckParm("-nosound"))
        return NULL;
    for (int i = 0; i < count; i++)
        if (!strcmp(sounds[i].sfx.name, name))
            return &sounds[i].sfx;
    if (count == SOUNDS || strlen(name) >= MAX_QPATH)
        return NULL;
    Sound *s = &sounds[count++];
    char path[MAX_QPATH + 8];
    strcpy(s->sfx.name, name);
    snprintf(path, sizeof path, "sound/%s", name);
    byte *p = COM_LoadTempFile(path);
    if (p)
        convert(s, p, com_filesize);
    if (getenv("QUAKE_SOUNDS")) {                       // 調べる用: 直した音を書く
        Sys_Printf("sound %s:", name);
        for (int i = 0; i < s->n; i++)
            Sys_Printf(" %d/%d", s->note[i].note, s->note[i].volume);
        Sys_Printf("\n");
    }
    return &s->sfx;
}

static void start(sfx_t *sfx, float loud, int entity, int channel)
{
    const Sound *s = (const Sound *)sfx;
    loud *= volume.value;
    if (!s || !s->n || loud < 0.05 || (entity != cl.viewentity && loud < 0.25) || (gt_playing() && loud < now.loud * 0.7))
        return;
    for (int i = 0; i < s->n; i++) {
        now.note[i].note = s->note[i].note;
        now.note[i].volume = 0.5 + fmin(1, loud) * 7 * sqrt(s->note[i].volume / 255.0);
    }
    now.loud = loud, now.entity = entity, now.channel = channel;
    gt_play(now.note, s->n, STEP);
}

void S_StartSound(int entity, int channel, sfx_t *sfx, vec3_t origin, float loud, float attenuation)
{
    vec3_t v;
    if (entity != cl.viewentity) {
        VectorSubtract(origin, ears, v);
        loud *= 1 - Length(v) * attenuation / 1000;     // もとの Quake と同じ: 1000 で聞こえなくなる
    }
    start(sfx, loud, entity, channel);
}

void S_LocalSound(char *name) { start(S_PrecacheSound(name), 1, cl.viewentity, -1); }

void S_StopSound(int entity, int channel)
{
    if (now.entity == entity && now.channel == channel)
        gt_quiet();
}

void S_StopAllSounds(qboolean clear) { (void)clear, gt_quiet(); }

void S_Update(vec3_t origin, vec3_t forward, vec3_t right, vec3_t up)
{
    (void)forward, (void)right, (void)up;
    VectorCopy(origin, ears);
    gt_sound();
}

void S_Init(void)
{
    Cvar_RegisterVariable(&volume);
    Cvar_RegisterVariable(&bgmvolume);
}

void S_AmbientOff(void) {}
void S_AmbientOn(void) {}
void S_Shutdown(void) {}
void S_TouchSound(char *name) { (void)name; }
void S_ClearBuffer(void) {}
void S_StaticSound(sfx_t *sfx, vec3_t origin, float loud, float attenuation) { (void)sfx, (void)origin, (void)loud, (void)attenuation; }
void S_ClearPrecache(void) {}
void S_BeginPrecaching(void) {}
void S_EndPrecaching(void) {}
void S_ExtraUpdate(void) {}
