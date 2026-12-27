// アプリが止まった場所の記録（例外・Ctrl-C。os/arch/aarch64/fault.c）。表示は、アプリが終わった後で os/slimcc/run.c が
// 関数名に直して出す（例外の中ではファイルを読めず、アプリの記号表もまだある）
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define FAULT_FRAMES 10

struct trap_frame;

typedef struct {
    bool valid;
    int core;               // 止まったコア
    const char *cause;      // 例外の原因（Ctrl-C なら nullptr）
    bool has_addr;          // 読み書きした番地（addr）があるか
    uint64_t addr;
    uint64_t pc;            // 止まった命令
    uint64_t lr;            // x30（葉の関数なら呼び出し元。フレームにまだ積んでいない）
    uint64_t frames[FAULT_FRAMES];   // フレームポインタ（x29）をたどった戻り先
    int nframes;
    // フレームポインタ: fps[0] は止まったときの x29、fps[k + 1] は frames[k] に戻る関数のフレーム（run -g の変数。2026-12-03）
    uint64_t fps[FAULT_FRAMES + 1];
} FaultRecord;

void fault_clear(void);
// 記録する（もう記録があれば何もしない。最初に止まったところを残す）
void fault_record(const struct trap_frame *f, const char *cause, bool has_addr);
const FaultRecord *fault_get(void);
// 止まったときのメモリを読む（スタックは止まったときの写しから。シェルに戻ると上書きされるため。読めなければ false）
bool fault_read(uint64_t addr, void *buf, uint64_t n);
