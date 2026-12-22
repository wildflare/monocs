# slimcc-a64 の元になったソース

- 元: slimcc（https://github.com/fuhsnn/slimcc、MIT ライセンス、`LICENSE` を参照）
- コミット: 2388c39989886fee05df045b6a669d684aee3946（2026-10-24）
- 同じものが `third_party/slimcc`（サブモジュール、無改造）にある。元との差分は次で見られる:

  ```sh
  diff -ru --exclude .git --exclude .github third_party/slimcc cc
  ```

slimcc は x86-64 専用。`cc/` ではこれを AArch64（Linux、および Monocs）向けに書き換えていく。

2026-12-22 に、長いファイルを役割ごとに分けた（parse.c → parse*.c、codegen.c → codegen.c・gen_*.c、preprocess.c → pp_*.c、
tokenize.c → tok_*.c、type.c → type*.c、slimcc.h → slimcc*.h）。元と関数ごとに比べるときは、`d563424` までの `cc/` を使うと
ファイルが対応している。どのファイルに何があるかは、`*_int.h` の頭の一覧（parse_int.h・gen_int.h・ir_int.h・asm_int.h・
pp_int.h・tok_int.h など）。
