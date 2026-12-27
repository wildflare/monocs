// スレッドの切り替え（os/kernel/sched.c。2026-12-04）
// void sched_switch(struct sched_ctx *from, const struct sched_ctx *to)
//   呼ばれた側が残すレジスタ（x19〜x30、sp、d8〜d15。AAPCS64）と FPCR・FPSR・TPIDR_EL0（TLS）・TPIDR_EL1（スタックの
//   あふれの基準）を from に書き、to から戻して ret する。割り込みを止めて呼ぶ（sched.c）。
//   新しいスレッドは、to の x30 を sched_thread_entry、x19 をそのスレッド（SchedThread *）にしておく
    .text
    .global sched_switch
    .type sched_switch, %function
sched_switch:
    stp     x19, x20, [x0, #0]
    stp     x21, x22, [x0, #16]
    stp     x23, x24, [x0, #32]
    stp     x25, x26, [x0, #48]
    stp     x27, x28, [x0, #64]
    stp     x29, x30, [x0, #80]
    mov     x9, sp
    str     x9, [x0, #96]
    stp     d8, d9, [x0, #104]
    stp     d10, d11, [x0, #120]
    stp     d12, d13, [x0, #136]
    stp     d14, d15, [x0, #152]
    mrs     x9, fpcr
    str     x9, [x0, #168]
    mrs     x9, tpidr_el0
    str     x9, [x0, #176]
    mrs     x9, tpidr_el1
    str     x9, [x0, #184]
    mrs     x9, fpsr
    str     x9, [x0, #192]

    ldp     x19, x20, [x1, #0]
    ldp     x21, x22, [x1, #16]
    ldp     x23, x24, [x1, #32]
    ldp     x25, x26, [x1, #48]
    ldp     x27, x28, [x1, #64]
    ldp     x29, x30, [x1, #80]
    ldr     x9, [x1, #96]
    mov     sp, x9
    ldp     d8, d9, [x1, #104]
    ldp     d10, d11, [x1, #120]
    ldp     d12, d13, [x1, #136]
    ldp     d14, d15, [x1, #152]
    ldr     x9, [x1, #168]
    msr     fpcr, x9
    ldr     x9, [x1, #176]
    msr     tpidr_el0, x9
    ldr     x9, [x1, #184]
    msr     tpidr_el1, x9
    ldr     x9, [x1, #192]
    msr     fpsr, x9
    isb
    ret
    .size sched_switch, . - sched_switch

// 新しいスレッドの最初: x19 = SchedThread *
    .global sched_thread_entry
    .type sched_thread_entry, %function
sched_thread_entry:
    mov     x0, x19
    mov     x29, xzr
    mov     x30, xzr
    b       sched_thread_main
    .size sched_thread_entry, . - sched_thread_entry
