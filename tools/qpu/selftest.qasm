# 前の os/kernel/qpu.c の試しのプログラム（qputest。2026-12-15 に消した）と同じもの。ユニフォーム: [書き出す先, 番号 q]
mov r0, unif                    # 書き出す先
mov r1, unif                    # q
mov r2, elem_num                # 0..15
ldi r3, 0x1a00                  # VPM の書き込み: 横、32 ビット、ストライド 1
add vw_setup, r3, r1            # 行 q
ldi r3, 4
shl r3, r1, r3
add r2, r2, r3                  # q * 16 + 要素の番号
ldi r3, 0x5A000000
or vpm, r2, r3
ldi r2, 7
shl r2, r1, r2                  # q << 7（VPM の行）
ldi r3, 0x80904000              # DMA の書き出し: 行 1、長さ 16、横
or vw_setup, r3, r2
or vw_addr, r0, r0              # 書き出しを始める
or r3, vw_wait, vw_wait         # 終わるまで待つ
nop ; thrend
nop
nop
