#ifndef _SLIMCC_SIGNAL_H
#define _SLIMCC_SIGNAL_H

#include_next <signal.h>

// Monocs（picolibc）: SA_SIGINFO の si_code の値（Linux の glibc と同じ値。picolibc の signal.h は SI_USER などしか
// 定義しない。awk の SIGFPE の関数が使う。2026-11-27）。Monocs が届けるシグナルは今のところ si_code を埋めない
#if defined(__MONOCS__) && !defined(FPE_INTDIV)
#define ILL_ILLOPC  1
#define ILL_ILLOPN  2
#define ILL_ILLADR  3
#define ILL_ILLTRP  4
#define ILL_PRVOPC  5
#define ILL_PRVREG  6
#define ILL_COPROC  7
#define ILL_BADSTK  8
#define FPE_INTDIV  1
#define FPE_INTOVF  2
#define FPE_FLTDIV  3
#define FPE_FLTOVF  4
#define FPE_FLTUND  5
#define FPE_FLTRES  6
#define FPE_FLTINV  7
#define FPE_FLTSUB  8
#define SEGV_MAPERR 1
#define SEGV_ACCERR 2
#define BUS_ADRALN  1
#define BUS_ADRERR  2
#define BUS_OBJERR  3
#define TRAP_BRKPT  1
#define TRAP_TRACE  2
#define CLD_EXITED  1
#define CLD_KILLED  2
#define CLD_DUMPED  3
#define CLD_TRAPPED 4
#define CLD_STOPPED 5
#define CLD_CONTINUED 6
#endif

// Monocs: pthread_sigmask は POSIX では <signal.h> で宣言する（picolibc にはない。gnulib が <signal.h> だけで使う。
// 2026-12-04）。pthread_kill は pthread_t（Monocs の <pthread.h>）が要るので、<pthread.h> だけ
#if defined(__MONOCS__) && __POSIX_VISIBLE
int pthread_sigmask(int __how, const sigset_t *__set, sigset_t *__old);
#endif

#endif
