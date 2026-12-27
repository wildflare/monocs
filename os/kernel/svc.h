// サービス（裏で動き続けるプログラム）。コア 3 で動かす（os/kernel/svc.c）
#pragma once

#include <stddef.h>
#include <stdint.h>

#define SVC_CORE    3
#define SVC_MAX     8

// FILE.c をコンパイルして、サービスとして始める。成功なら 0
int svc_start(const char *path, int argc, char **argv);
// 名前（ファイル名から .c を除いたもの）のサービスを止める。成功なら 0
int svc_stop(const char *name);
// 次に読み込むサービスの _Thread_local の変数を置き始める位置（TP から。os/slimcc/run.c がつなぐときに使う）
int64_t svc_tls_base(void);
// 一覧を表示する
void svc_list(void);
// 起動時に /etc/services.txt（古い SD カードは /services.txt）に書いたサービスを始める
void svc_autostart(void);
// サービスのコアが例外で止まっていたら、後始末をする（シェルが入力を待つ間に呼ぶ）
void svc_check(void);

// ファイルや TCP の接続の持ち主: 今動いているのがサービスなら、その番号 + 1。アプリ・カーネルなら 0、
// system() で入れ子に動かしているアプリは -1、-2…（app_owner。os/kernel/app.c）
int svc_owner(void);
// top: i 番目（0〜）の枠のサービスの名前と service_poll の中にいた時間（cntpct のカウント）。空なら false
bool svc_stat(int i, char *name, size_t size, uint64_t *busy_ticks, uint64_t *polls, uint64_t *work_polls);
bool svc_running(void);         // サービスのコアでサービスが動いているか
void svc_name_samples(void);    // perf record -s: サービスの番地のサンプルに名前を付ける（シェルから）
uint64_t svc_sleeps(void);     // サービスのコアが眠った回数

// サービスの関数を見張る（2026-12-04）。コア 0 のタイマー割り込みから: 長く戻らないサービスをコア 3 に知らせる
void svc_tick(void);
// コア 3 の例外・メールボックスの割り込みから: サービスの関数の中なら、戻る先を変えて true（why は例外 SVC_FAULT か時間切れ SVC_STUCK）
enum { SVC_FAULT = 1, SVC_STUCK = 2 };
bool svc_redirect(uint64_t *elr, int why);
// コア 3 が OS のロックを待つ・持っていた時間を、見張りの時計から外す（os/kernel/lock.c）
void svc_guard_exclude(uint64_t ticks);
