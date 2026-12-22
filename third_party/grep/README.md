# FreeBSD の grep

- 元: https://github.com/freebsd/freebsd-src の `usr.bin/grep`（a74c77cc7bed8dba50e976a7be2aa0094ee27b61、2026-06-14。「2.6.0-FreeBSD」）。2026-12-22 に写した
- 書き換えていない（zgrep・Makefile.depend・tests は入れていない）。`LICENSE` は、各ファイルの頭の許諾（BSD 2 条項）を集めたもの
- Monocs で動かすための部品は `tools/grep`（`mkgrep.sh` が `/usr/bin/grep` のフォルダを作る）
