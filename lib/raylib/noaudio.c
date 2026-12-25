// raylib の音の関数の、空の代わり（Monocs には音がない。raylib の raudio.c は入れていない）
//
// 本物も、音の出る機械がなければ知らせを出して黙って動くので、同じにする。音のあるゲームも、音なしでそのまま動く
#include "raylib.h"
#include <stddef.h>

#pragma GCC diagnostic ignored "-Wunused-parameter"

void InitAudioDevice(void) { TraceLog(LOG_WARNING, "AUDIO: there is no sound on this platform"); }
void CloseAudioDevice(void) {}
bool IsAudioDeviceReady(void) { return false; }
void SetMasterVolume(float volume) {}
float GetMasterVolume(void) { return 0; }
Wave LoadWave(const char *fileName) { return (Wave){0}; }
Wave LoadWaveFromMemory(const char *fileType, const unsigned char *fileData, int dataSize) { return (Wave){0}; }
bool IsWaveValid(Wave wave) { return false; }
Sound LoadSound(const char *fileName) { return (Sound){0}; }
Sound LoadSoundFromWave(Wave wave) { return (Sound){0}; }
Sound LoadSoundAlias(Sound source) { return (Sound){0}; }
bool IsSoundValid(Sound sound) { return false; }
void UpdateSound(Sound sound, const void *data, int frameCount) {}
void UnloadWave(Wave wave) {}
void UnloadSound(Sound sound) {}
void UnloadSoundAlias(Sound alias) {}
bool ExportWave(Wave wave, const char *fileName) { return false; }
bool ExportWaveAsCode(Wave wave, const char *fileName) { return false; }
void PlaySound(Sound sound) {}
void StopSound(Sound sound) {}
void PauseSound(Sound sound) {}
void ResumeSound(Sound sound) {}
bool IsSoundPlaying(Sound sound) { return false; }
void SetSoundVolume(Sound sound, float volume) {}
void SetSoundPitch(Sound sound, float pitch) {}
void SetSoundPan(Sound sound, float pan) {}
Wave WaveCopy(Wave wave) { return (Wave){0}; }
void WaveCrop(Wave *wave, int initFrame, int finalFrame) {}
void WaveFormat(Wave *wave, int sampleRate, int sampleSize, int channels) {}
float *LoadWaveSamples(Wave wave) { return NULL; }
void UnloadWaveSamples(float *samples) {}
Music LoadMusicStream(const char *fileName) { return (Music){0}; }
Music LoadMusicStreamFromMemory(const char *fileType, const unsigned char *data, int dataSize) { return (Music){0}; }
bool IsMusicValid(Music music) { return false; }
void UnloadMusicStream(Music music) {}
void PlayMusicStream(Music music) {}
bool IsMusicStreamPlaying(Music music) { return false; }
void UpdateMusicStream(Music music) {}
void StopMusicStream(Music music) {}
void PauseMusicStream(Music music) {}
void ResumeMusicStream(Music music) {}
void SeekMusicStream(Music music, float position) {}
void SetMusicVolume(Music music, float volume) {}
void SetMusicPitch(Music music, float pitch) {}
void SetMusicPan(Music music, float pan) {}
float GetMusicTimeLength(Music music) { return 0; }
float GetMusicTimePlayed(Music music) { return 0; }
AudioStream LoadAudioStream(unsigned int sampleRate, unsigned int sampleSize, unsigned int channels) { return (AudioStream){0}; }
bool IsAudioStreamValid(AudioStream stream) { return false; }
void UnloadAudioStream(AudioStream stream) {}
void UpdateAudioStream(AudioStream stream, const void *data, int frameCount) {}
bool IsAudioStreamProcessed(AudioStream stream) { return false; }
void PlayAudioStream(AudioStream stream) {}
void PauseAudioStream(AudioStream stream) {}
void ResumeAudioStream(AudioStream stream) {}
bool IsAudioStreamPlaying(AudioStream stream) { return false; }
void StopAudioStream(AudioStream stream) {}
void SetAudioStreamVolume(AudioStream stream, float volume) {}
void SetAudioStreamPitch(AudioStream stream, float pitch) {}
void SetAudioStreamPan(AudioStream stream, float pan) {}
void SetAudioStreamBufferSizeDefault(int size) {}
void SetAudioStreamCallback(AudioStream stream, AudioCallback callback) {}
void AttachAudioStreamProcessor(AudioStream stream, AudioCallback processor) {}
void DetachAudioStreamProcessor(AudioStream stream, AudioCallback processor) {}
void AttachAudioMixedProcessor(AudioCallback processor) {}
void DetachAudioMixedProcessor(AudioCallback processor) {}
