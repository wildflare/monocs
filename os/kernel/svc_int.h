// サービス（svc.c・svc_run.c）の中だけの宣言

#pragma once
#include "svc.h"
#include "apptls.h"
#include "../../cc/libslimcc.h"

typedef int (*start_fn)(int argc, char **argv);
typedef int (*poll_fn)(void);
typedef void (*stop_fn)(void);

typedef struct {
    bool used;
    volatile bool active;
    char name[32];
    char path[128];
    SlimccImage *img;
    start_fn start;
    poll_fn poll;
    stop_fn stop;
    int argc;
    char **argv;
    uint64_t busy_ticks;    // service_poll の中にいた時間（cntpct のカウント。top）
    uint64_t polls, work_polls;     // 呼んだ回数、そのうち仕事をした回数（top）
    uint64_t max_ticks;     // いちばん長かった service_poll の 1 回（svc の一覧）
    uint64_t max_out_ticks; // そのうち OS のロックの外の時間がいちばん長かった 1 回（見張りが数える時間）
    volatile int failed;    // 止めた理由（SVC_FAULT・SVC_STUCK）。コア 0 が記録して片付ける
    uint64_t failed_pc;     // 止めたときの番地
    bool has_tls;           // _Thread_local の変数がある（tls はコア 3 の TLS の中の場所と初期値）
    AppTls tls;
} Service;

extern Service svcs[SVC_MAX];

#define SVC_LIMIT_SEC 5     // これより長く戻らないサービスは止める

// シェル（コア 0）からサービスのコアへの頼みごと（svc.c の post が書き、svc_run.c の runner が片付ける）
enum { CMD_NONE, CMD_START, CMD_STOP };
extern volatile int svc_cmd;
extern volatile int svc_cmd_idx;
extern volatile int svc_cmd_result;
extern volatile bool svc_cmd_done;
extern volatile bool svc_runner_on;     // サービスのコアで runner が動いている

void svc_runner(void *arg);         // サービスのコアで動き続ける（svc_run.c）
