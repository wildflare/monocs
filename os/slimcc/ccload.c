// 動いているプログラムの中に、C のソースをその場でコンパイルして読み込む（monocs_cc_load。アプリの BASIC が
// 自分の作った C を動かすのに使う）。読み込んだものは、アプリと同じく OS の関数を名前で呼べる。アプリの中の名前は
// 見えないので、アプリの関数や変数は番地で渡す

#include <stdio.h>
#include <string.h>
#include "../kernel/lock.h"
#include "../kernel/svc.h"
#include "../libc/heap.h"
#include "cpu.h"
#include "cmd.h"
#include "run.h"
#include "run_int.h"

// コンパイルはカーネル用のヒープで（os/slimcc/cmd.c の slimcc_cmd_app と同じ理由）、つないだ結果はアプリのヒープに
// 置く（機械語は実行できる塊に）。外さずに終わっても、アプリの終わりに捨てられる（ヒープと一緒に・exec_free_owner）
void *slimcc_app_load(const char *path, const char *text, const char *const *flags)
{
    if (cpu_id() != 0 || svc_owner() > 0)
        return nullptr;
    int n = 0;
    abort_defer_begin();
    malloc_kernel_begin();
    SlimccObj **objs = run_compile_program(path, text, flags, false, &n);
    malloc_kernel_end();
    SlimccImage *img = objs ? run_link_objs(objs, n, false, svc_owner(), nullptr) : nullptr;
    malloc_kernel_begin();
    if (objs)
        run_free_objs(objs, n);
    malloc_kernel_end();
    abort_defer_end();
    // TLS の変数は、もう動いているスレッドに場所を足せないので受け付けない
    const void *init;
    size_t isz, size, off;
    if (img && slimcc_image_tls(img, &init, &isz, &size, &off)) {
        fprintf(stderr, "%s: thread-local variables are not supported here\n", path);
        slimcc_free_image(img);
        img = nullptr;
    }
    return img;
}

void *slimcc_app_symbol(void *img, const char *name) { return img ? slimcc_symbol(img, name) : nullptr; }

void slimcc_app_unload(void *img)
{
    if (img)
        slimcc_free_image(img);
}
