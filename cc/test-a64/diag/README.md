# エラーの表示の試験（make cc-test の 15）

`*.c` を `slimcc -fsyntax-only` でコンパイルし、標準エラーが `*.expect` と同じか比べる。
表示の形（GCC と同じ `FILE:LINE:COL: error:`、行番号付きの行と印、直し方の案）と、よくあるまちがいの文。
直したら `sh test-a64/diag/update.sh` で `*.expect` を作り直し、差を目で確かめる。
