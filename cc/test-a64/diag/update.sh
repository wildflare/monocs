#!/bin/sh
# *.expect を今の slimcc の出力で作り直す（cc/ で動かす）
cd "$(dirname "$0")/../.." || exit 1
for f in test-a64/diag/*.c; do
    (cd test-a64/diag && ../../slimcc -fsyntax-only "$(basename "$f")" 2> "$(basename "${f%.c}").expect")
done
(cd test-a64/optinfo && ../../slimcc -fopt-info-all -c -o /dev/null loops.c 2> loops.expect)
