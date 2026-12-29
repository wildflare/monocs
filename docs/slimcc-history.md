# slimcc の開発の記録（CLAUDE.md から移したもの）

2026-12-29 に、CLAUDE.md を短くするために、コンパイラの経緯の部分を**そのままの文で**移した。はじめて読むなら `docs/slimcc-book.md`、
出すコードの改良の細かい記録は `docs/slimcc-codegen.md`、コンパイルの速さは `docs/slimcc-compile-speed.md`。

書いた時点の記録なので、今とは違うことがある（ファイルの名前は 2026-12-22 に変わった。対応は `docs/slimcc-codegen.md` の 0.1）。
「上の」「下の」は、元の CLAUDE.md の中での位置を指す。

## コンパイラの作り（2026-11-04〜）

- slimcc-a64（`cc/`）の状況:
  - 元にした slimcc は `cc/UPSTREAM.md` に記録（2388c39）。`third_party/slimcc` は無改造で残し、`cc/` を直接書き換える。
  - プラットフォームは `cc/platform/linux-aarch64.c`（`cc/platform.c` はそのシンボリックリンク）。
  - フロントエンドは AArch64 向け（予定義マクロ、`char` は符号なし、`wchar_t` は `unsigned int`、`va_list` は AAPCS64 の構造体、long double は binary128 の値、`_BitInt` は幅 65 以上で 16 バイト単位・境界 16、名前のないビットフィールドも構造体の境界に効く）。値は Pi 5 の GCC 14 と照合している（`cc/test-a64/`）。
  - `__int128` は当面 `_BitInt(128)` として扱う（aarch64 の glibc・カーネルヘッダーが `__uint128_t` を使うため）。`__SIZEOF_INT128__` は定義していない。
  - `-fsyntax-only` を追加した（構文解析と型検査まで）。
  - 中間表現（SSA）を使うコード生成（2026-11-06、`cc/ir.inc`。`codegen.c` の末尾で取り込む）: 既定で使う（`-fno-slimcc-ir` で今までのコード生成だけ）。ユーザーと合意して、今までのコード生成の改良ではなく作り直し（B 案）を選んだ。
    - 関数ごとに AST から基本ブロックと SSA の命令を作る（Braun らの方法）→ 定数の畳み込みと簡約、不要な拡張の除去、GVN（支配木、Cooper らの方法）、DCE → アドレッシングモードへの畳み込み → SSA を抜ける（重要な辺を分け、phi を並列コピーとして並べる）→ 穴のある生存区間の線形走査（Wimmer and Franz。コピーの両側をヒントでつなぐ）→ 出力。
    - 値の表し方: 整数とポインタは 64 ビットのレジスタに、型に合わせて拡張した形で持つ。符号つきの int の加減乗除はあふれない（未定義動作。GCC と同じ前提）として拡張し直さない。符号なしの 32 ビットの演算は w レジスタの命令。浮動小数点は別の組（v16〜v29、呼び出しをまたぐものは v8〜v15）。
    - レジスタ: x9〜x15・x19〜x28（呼び出しをまたぐ値は x19〜x28）。x0〜x7 は引数・戻り値・インラインアセンブリのオペランド・TLS のアドレス計算に、x16・x17・x8・v30・v31 は作業用に使い、値には割り当てない。
    - 扱えない関数（long double、可変長引数の関数、スタックで渡す引数、計算型の goto、asm goto、x0〜x7 以外を壊すインラインアセンブリなど）は、今までのコード生成（`gen_fn_code`）が出力する。理由は環境変数 `SLIMCC_IR_WHY` で表示できる。カーネル全体（slimcc・picolibc の一部を含む）で 52（2026-11-06。ほとんどが long double の引数・戻り値と setjmp）。
      - 中間表現で扱うようにしたもの（2026-11-06）: goto のラベル（関数本体・`__label__`）、`nullptr_t`、アトミック操作（`IR_CAS`・`IR_XCHG`。ldaxr・stlxr のループで x0〜x5 を使う。整数・ポインタだけで、float・double は今までのコード生成）、`_Atomic` の整数・ポインタの読み出し（ldar。アドレッシングモードに畳み込まず、冗長な読み出しの除去はここで知っている中身を捨てる。`_Atomic` の変数は SSA にしない）。カーネルのロックの関数などが入り、73 → 52。
      - long double を中間表現で扱うこと（残りの 52 のうち 35）は見送り（ユーザーと合意、2026-11-07。q レジスタの割り当てと演算の呼び出しが要る大きな作業で、呼ばれる回数が少なく速さはほとんど変わらないため）。
    - インラインアセンブリを含む関数は、今までと同じく x19・x20 を `[x29 - 16]` に退避する（フレームの形を前提にしたアセンブリがある。`test/asm.c`）。
    - `sqrt`・`fabs` は命令にする（`sqrt` は負の数のときだけ errno のために関数を呼ぶ。Monocs の picolibc は `want-math-errno=false` なので errno は変わらない）。浮動小数点の演算は共通部分式の除去をしない（`fesetround` で丸めモードを変えるコードがあるため）。
    - 効果: 自己コンパイル 569 → 488ms、.text 604 → 428KB、nbody 1328 → 560ms（GCC -O2 は 306ms）、slimcc 版のカーネル 1,063,800 → 875,656 バイト。実機の primes_mc（1 コア）は 1265 → 1338ms（64 ビットの sdiv・mul・msub が A53 では遅い）→ 下の 32 ビットの扱いで 1153ms。
    - 確認: `make cc-test`（GCC との呼び出し規約の互換性、2・3 世代目の一致を含む）、`make ld-test`、カーネルとセルフホストの一致（GCC 版・slimcc 版、2 世代目）、実機。
    - インライン展開（2026-11-06）: 中間表現を作るときに、小さな関数（最適化した後の命令が 12 個まで、`always_inline` は 150 個まで。深さ 4 まで）の本体を呼び出し元に展開する。展開できるのは、先に定義され中間表現にできた関数で、インラインアセンブリ・構造体の引数や戻り値のないもの。`return` は結果の変数への代入と出口への分岐になる。
      - slimcc は宣言ごとに AST の領域（`ast_arena`）を捨てるので、展開できる関数の AST は残す（`ast_arena_keep`、`cc/alloc.c`）。
      - 展開した関数は、static の局所変数（文字列リテラルなど）を持つときだけ出力する対象に加える（持たなければ、ほかから呼ばれない限り出力しない）。
      - しきい値 30 では .text が約 2 割増え、ベンチマークの速さは変わらなかったので 12 にした（.text 429 → 452KB）。
      - 同時にコンパイルの時間を削った: 呼び出しをまたぐかの判定を二分探索に、生存区間を作るときは立っているビットだけをたどる、中間表現の確保を塊からの切り出しに（自己コンパイル 722 → 543ms）。
      - 確認: `make cc-test`、`make ld-test`、カーネルとセルフホストの一致（GCC 版・slimcc 版、2 世代目）、実機（hello、primes_mc、libc_mc、セルフホストのビルド 26 秒）。slimcc 版のカーネルは 889,656 バイト。
    - 32 ビットの値（2026-11-06、`ir_mark_low32`）: 下位 32 ビットだけが使われる値（使う側が 32 ビット以下のストア、w レジスタの演算・比較、sxtw、cbz、phi）に印を付け、符号つきの int の演算を w レジスタの命令にして符号拡張を省く。int の割り算・余りはいつも w レジスタの命令（A53 では 64 ビットの割り算が遅い）。比較は、両方が符号拡張した 32 ビットなら w レジスタで、ゼロ拡張なら等しいかと符号なしの比較のときだけ。
      - 実機: primes_mc（1 コア）1338 → 1153ms、primes 55 → 47ms。Pi 5 ではほとんど変わらない。
      - 直した不具合: `ir_fits` が phi に付けた「調べ中」の印を残し、同じ問い合わせの中で 2 回目に聞かれると「収まる」と答えていた（gen2 の内蔵アセンブラが誤った）。印は調べ終わったら消し、仮定は同じ幅・符号の問い合わせにだけ使う。
    - 冗長な読み出しの除去（2026-11-06、`ir_load_elim`）: 同じ場所をもう一度読むとき・書いた直後に読むときは、その値を使う。基本ブロックごとに「わかっている中身」の表を持ち、合流では全前任で一致するものだけ残す。重なりの判断は、同じ土台・同じ添字で範囲が重ならない、または同じ構造体の重ならない別のメンバー（読み書きに構造体の型とメンバーの位置の目印 `mem_struct`・`mem_off` を付ける。共用体には付けない。C の型の規則による）。呼び出し・memcpy・インラインアセンブリで全部消す。
    - sqrt の確認を省く（`ir_mark_sqrt`）: 引数が負にならない（x*x、負にならないものの和・積、fabs、sqrt、0 以上の定数）なら、errno のための確認と呼び出しをしない（NaN でも errno は変わらない）。呼び出しとしても扱わない。
    - 積和演算（2026-11-06。ユーザーと合意）: 1 つの式の中の a*b+c、c+a*b、c-a*b、a*b-c（複合代入も）を fmadd・fmsub・fnmsub にする。GCC と同じく、既定は GNU の規格（gnu17・gnu23。`run` の既定）のときだけで、ISO の規格（-std=c17 など。picolibc・カーネルは ISO）ではしない。`-ffp-contract=on`・`off` で変えられる。丸めが 1 回なので、最後の桁が変わることがある。3 つ目の引数を読むため、v29 も作業用にした（割り当ては 21 個）。
    - 効果: nbody（Pi 5）559 → 530（sqrt）→ 443ms（積和演算。GCC -O2 は 301ms。GCC のベクトル化・積和演算なしは 444ms）。実機（Cortex-A53）では積和演算の効果はほとんどない（積和演算の遅延が掛け算と足し算の合計と同じくらいのため。300k ステップで 555 → 564ms、ばらつきの範囲）。冗長な読み出しの除去は nbody では効かない（L1 に当たるので）。残りの差は、番地の計算の強度の削減、ldp・stp、命令の並べ方、ベクトル化。
    - 確認: picolibc は変わる（読み出しの除去などで）が、`tools/picolibc/libctest.c` の出力（2133 行）は GCC 版の picolibc と一致。
    - 教訓: 出力の命令は「入力をすべて読んでから結果を書く」こと（区間を半開にして、最後に使う値と結果に同じレジスタを割り当てるため。`sqrt` の展開で破って誤った）。Cortex-A53 の速さは Pi 5 や QEMU と違うので、実機でも測る。
  - コード生成（`cc/codegen.c`）は AArch64 用に書き直した（x86-64 版の構成を引き継いだスタックマシン方式。最適化はほとんどない）。レジスタの使い方とフレームの形は、ファイル冒頭のコメントにある。
    - 改善（2026-11-05）: 局所変数を `[x29, #ofs]` で直接読み書きする（代入・複合代入・後置の増減も）。二項演算で右辺が定数・局所変数・局所変数のアドレスなら一時スタックを使わず、12 ビットの即値は命令に埋め込む。交換できる演算は左右を入れ替える。2 のべき乗の掛け算はシフトにする。浮動小数点の右辺が局所変数なら直接読む。
    - レジスタ割り当て（2026-11-05）: アドレスの要らないスカラーの局所変数（引数を含む）を、使われる回数（ループの中ほど重く数える）の多い順に x21〜x28、d8〜d15 に置く（関数の入口と出口で退避・復元）。関数ごとに出力を捨てる「下見」のコード生成をして、アドレスやメモリが必要な変数（`gen_addr` など。`pin_var`）と使われる回数（`note_var_use`）を調べてから、本番を生成する。`setjmp` などを呼ぶ関数では割り当てない。レジスタの変数は演算・比較・`sxtw` でそのまま使い、結果を使わない `x++`・`x += 定数` は 1 命令にする。
      - 効果: primes 1824ms → 1191ms（gcc -O2 は 1069ms）、nbody 1856ms → 1516ms、strhash 524ms → 488ms。自己コンパイルは 593ms → 584ms（コード生成が 2 回になる分と相殺）。slimcc 版のカーネルの上でのセルフホストのビルドは 72 秒 → 79 秒（QEMU。下見の分だけ遅くなった）。
      - 下見では出力の文字列を作らない（`emit_out`。引数に副作用のある呼び出しがあるので、引数は評価する）。下見の負担はコンパイル時間の約 7%。
    - アドレッシングモード（2026-11-05）: 構造体のメンバーは `[base, #ofs]`（入れ子のオフセットをまとめる）、配列の要素は `[base, index, lsl #k]`（レジスタの int の添字は `[base, wN, sxtw #k]`）で読む。要素の大きさが 2 のべき乗でなければ `madd` で 1 命令にする。局所変数の配列やレジスタのポインタを土台にする書き込み・複合代入も直接行う（`addr_nocode`）。
      - 効果（ここまでの合計）: .text 801KB → 523KB、自己コンパイル 735ms → 535ms、primes 1898ms → 1160ms（gcc -O2 は 1065ms）、nbody 2025ms → 1329ms（301ms）、strhash 553ms → 465ms（408ms）。slimcc 版のカーネル 1.48MB → 993KB、その上でのセルフホストのビルド 約 96 秒 → 70 秒（QEMU）。
      - 注意: `make cc-test` で見つからず、カーネルのビルド（`make kernel-slimcc`）で見つかった不具合があった。コード生成を変えたら、カーネルのビルドとセルフホストの一致も確かめる。
      - 注意: 文字列をポインタで比べない（GCC は同じ文字列リテラルをまとめるが slimcc はまとめないので、2 世代目と 3 世代目が食い違った）。
    - 効果（`cc/test-a64/bench.sh`。2 世代目の .text、自己コンパイルの時間、ベンチマーク）: .text 801KB → 563KB、自己コンパイル 735ms → 593ms、nbody 2025ms → 1856ms（gcc -O2 は 301ms）、primes 1898ms → 1824ms（1087ms）、strhash 553ms → 524ms（412ms）。slimcc 版のカーネルは 1.48MB → 1.06MB、その上でのセルフホストのビルドは約 96 秒 → 72 秒（QEMU）。
  - 呼び出し規約は AAPCS64（Linux）。HFA、16 バイトを超える構造体の参照渡し、x8 による戻り値の領域、可変長引数（va_list は AAPCS64 の構造体）に対応。GCC との互換性は `test-a64/abi_gen.py` で両方向に確かめている。
  - long double（binary128）は q レジスタで扱い、演算と変換は libgcc の関数（`__addtf3` など）を呼ぶ。Monocs で使うときは、これらの関数をカーネル側に用意する（OS API 表には登録済み）。
  - アトミック操作は LSE 命令を使わず、`ldaxr`/`stlxr` のループ、`ldar`、`dmb ish` で行う。
  - インラインアセンブリのオペランドは、制約 r、w、m（Q）、即値、Z、g、X、数字、修飾子 w、x、s、d、q、h、b、c、a、l に対応。`asm goto` の出力は、ラベルへ飛ぶ経路でも書き戻す。未対応: ビットフィールドへの出力、条件フラグの出力（`=@cc…`）。
  - PIE では、その翻訳単位で定義していない変数を GOT 経由で参照する（AArch64 の GNU ld は、PIE での adrp によるコピー再配置を解決できないため）。
  - `test/` は 106 本すべてが、Pi 5 と `qemu-aarch64 -cpu cortex-a53` で通る。x86-64 を前提にしていた 12 本は、`#if` で AArch64 の期待値を加えた（x86-64 の期待値も残してある）。`asm.c`、`inline_asm.c` には AArch64 版のテストを書いた。
  - 内蔵アセンブラ（`cc/assembler.c`）: codegen.c が出力する GNU as 形式のテキストとインラインアセンブリを、機械語・シンボル・リロケーションの表（`AsmObj`）にする。方式はユーザーと合意済み（2026-11-04）: 命令ごとの API に書き換えず、テキストを読む内蔵アセンブラにした（インラインアセンブリにもアセンブラが必要なため）。
    - GNU as と同じ結果にしている（同じセクション内のローカルなシンボルへの PC 相対分岐はアセンブル時に解決、ローカルなシンボルへのリロケーションはセクション＋オフセット、TLS セクションのシンボルは STT_TLS など）。
    - 確認: `slimcc -dump-internal-as file.s` と `test-a64/objdump.py`（GNU as の .o を同じ形式にする）の出力を `test-a64/asm_compare.sh` で比べる。網羅テストは `test-a64/asm_gen.py`（ビットマスク即値の全パターンなど）。
    - 未対応: `-g` の行番号情報（.loc は読み飛ばす）、`.cfi_*`（読み飛ばす）、マッピングシンボル（$x、$d）。
  - ELF の .o の書き出し（`asm_write_elf`）。内蔵アセンブラが既定で、`-fno-integrated-as` か `-g` のときだけ外部の as を使う。リンクは今も外部の ld。
    - アプリが定義する TLS の変数は、Monocs がつなぐとき（slimcc_link_tls_base）だけ扱う（2026-12-11。Linux の slimcc-jit は扱わないので `test/tls.c`、`tls2.c` は対象外）。カーネルの TLS の変数（errno）への参照は扱う（マルチコアの段階 3）。
  - libslimcc（メモリ上でのコンパイルとリンク。API は `cc/libslimcc.h`）: `slimcc_compile`（ソース → `AsmObj`）、`slimcc_link`（メモリ上に配置し、リロケーションを解決。範囲外の分岐はスタブ、定義していない変数は GOT 経由）、`slimcc_symbol`。
    - `-DSLIMCC_LIBRARY` でビルドする（`cc/Makefile` の `*.lib.o`、カーネルは `build/slimcc/`）。エラーは `cleanup_exit` から longjmp で戻り、NULL を返す。
    - slimcc は解放しないメモリが多いので、コンパイル中の確保をゾーン（`cc/zone.c`）から行い、終わったらまとめて捨てる。各ファイルの静的な状態は `*_reset` で初期化し直す。ゾーンの外（open_memstream など libc 内部の確保）に置くものは個別に解放する。
    - Monocs 用のプラットフォームは `cc/platform/monocs.c`（picolibc 用に GCC の型マクロを定義）。
    - アプリが定義する TLS の変数は、Monocs がつなぐとき（slimcc_link_tls_base）だけ扱う（2026-12-11。Linux の slimcc-jit は扱わないので `test/tls.c`、`tls2.c` は対象外）。カーネルの TLS の変数（errno）への参照は扱う（マルチコアの段階 3）。
    - 確認: `make cc-test` の 12（Linux の `slimcc-jit` で test/ をメモリ上で実行、100 回コンパイルしてもメモリが増えない）。
  - セルフホストの段階 1（2026-11-04）: カーネル全体（OS、FatFs、組み込みの libslimcc、`.S`）を slimcc-a64 でコンパイルできる（`make kernel-slimcc`）。QEMU で起動し、組み込みの slimcc でアプリをコンパイル・実行できる。リンクは GNU ld。最適化がないので kernel8.img は約 1MB（GCC 版は約 470KB）。
    - 内蔵アセンブラに `.macro`/`.endm`、`ldr Rt, =式`（リテラルプール。`.ltorg`）、SYS 命令の別名（`tlbi`、`ic`、`dc`、`at`）を足した。GNU as と同じ結果（`cc/test-a64/asm/*.asm`、`make cc-test` の 10）。
    - 段階 2（2026-11-04）: 自作のリンカ slimld（`cc/ld.c`、API は `cc/ld.h`、Linux 用のコマンドは `cc/ld_main.c`）。ELF の .o と .a を読み、`os/boot/linker.ld` と同じ配置で kernel8.img を直接書く（配置は ld.c の表。linker.ld を変えたら ld.c も合わせる）。
      - GNU ld と同じ結果にしている（.a のメンバーの選び方と順、入力セクションの並びと境界、孤立セクション .got・.got.plt・.fini_array_onexit の位置、未定義の弱いシンボルの扱い）。違うのは 2 点: GOT の項目の並び（slimld は最初に参照された順）、SHF_MERGE のセクションの統合をしない（イメージが数百バイト大きくなる）。
      - 確認: `make ld-test`。GNU ld には SHF_MERGE を消した入力（`cc/test-a64/nomerge.py`）を渡し、GOT の項目の位置以外がバイト単位で一致することを `cc/test-a64/ld_compare.py` で確かめる。slimld でリンクしたカーネルは QEMU で起動し、test/ が通る。
      - 未対応: COMMON シンボル、SHF_MERGE の統合、ELF の出力（gdb 用の kernel.elf は作らない）。TLS は段階 3（マルチコア）で対応。
    - 段階 3・4 は完了（上の「セルフホスト」）。
    - 計画（ユーザーと合意、2026-11-04）: 2. 自前のリンカ（ELF の .o と .a から kernel8.img を直接作る）、3. Monocs 上でのビルド（.o を SD カードに書き、リンクする。ビルドの手順は C のスクリプトを `run` で動かす）、4. Monocs 上で作った kernel8.img が Linux 上のクロスビルドと一致することの確認。picolibc と libgcc は当面 GCC でビルドした .a を使う。
  - TODO: 名前のないビットフィールドの扱いは GCC の動作に合わせた。AAPCS64 の該当条項を確認して `cc/parse.c` の struct_decl に出典を書く。

## picolibc・libgcc（2026-11-05〜）

- picolibc の slimcc でのビルド（2026-11-05、`make picolibc-slimcc`）: meson が GCC で設定した `build/picolibc` の `compile_commands.json` を読み、コンパイラを `cc/slimcc-monocs` に置き換えてコンパイルし、GCC 版と同じメンバー・同じ順の `libc.a` を作る（`tools/picolibc/build.py`。設定 `picolibc.h` などは GCC のときのもの）。
  - 複素数の関数（libm/complex の 72 本）は 2026-12-11 まで除いていた（slimcc が `_Complex` に対応していなかった）。今は全部入る。
  - `memcpy`・`memset`・`strlen` などは picolibc のアセンブリ版（NEON を使う .S）を使う。そのため picolibc のビルドにだけ `-D__ARM_NEON=1 -D__ARM_FEATURE_UNALIGNED=1` を渡す（slimcc は `arm_neon.h` の組み込み関数に対応していないので、アプリには定義しない）。QEMU で memcpy は C 版の約 2.2 倍、memset は約 3 倍速く、GCC 版と同じ速さ。
  - 内蔵アセンブラの SIMD: add・sub・addp・cmeq（0 との比較も）・cmhs・cmhi・cmgt・cmge・umaxp・uminp・umax・umin・bsl・bit・bif・shrn・rshrn・dup・ld1・st1（ほかに既存の and・orr・eor・bic・mov・fmov・ldr/str/ldp/stp の q レジスタ）。ccmp・ccmn、マクロのキーワード引数（`name=value`）も足した。GNU as と一致（`cc/test-a64/asm/neon.asm`）。
  - 確認: `tools/picolibc/libctest.c`（printf・strtod・数学関数・文字列・qsort・malloc など 2133 行の出力）が、GCC 版と slimcc 版の picolibc で一致する。
  - そのために足したもの: Monocs 用のプラットフォームに GCC の浮動小数点の予定義マクロ（`__FLT_*`、`__DBL_*`、`__LDBL_*`）と、picolibc が使う組み込み関数のマクロ（`__builtin_isnan`、`__builtin_huge_val`、`__builtin_signbit`、`__builtin_isless`、`__builtin_clz` など。`cc/platform/monocs.c` の gcc_builtin_macros）。条件が定数の `?:` は選ばれる側だけを出す（`cc/codegen.c`）。内蔵アセンブラに `. = 式`、`.variant_pcs`、整数の接尾辞（`1LL`）。slimcc の `limits.h` は Monocs で `INT_MAX` などを自分で定義する（picolibc の `limits.h` が `__GNUC__` のときコンパイラに任せるため。`__GNUC__` を定義してからアプリで `INT_MAX` が使えなくなっていたのも、これで直った）。
  - OS API 表に、`isnan`・`isinf`・`fpclassify` などのマクロが呼ぶ関数（`__isnand` など）、`ctype.h` のマクロが参照する `_ctype_b`、数学関数（`asinh`、`sqrtl` など）を足した。
- libgcc の置き換え（2026-11-05）: slimcc 版のカーネルとセルフホストは libgcc を使わない。long double（binary128）の演算・比較・変換は `cc/rt/softfp128.c`、`__clear_cache` は `cc/rt/clear_cache.c`（自作。GCC 版のカーネルは今も libgcc）。
  - 結果・例外フラグ・丸めモードは libgcc と同じ（`cc/rt/test_softfp.c` で 1 億件以上をビット単位で比較。`make cc-test` の 13）。
  - 速さ（2026-11-06）: 割り算は Knuth の Algorithm D（32 ビットずつ、`udiv` で商を見積もる）、`clz` は命令。両方が正規化数のときの足し算・引き算・掛け算は、128 ビットの値を 2 つの `uint64_t` の局所変数で持つ速い道（`add_fast`・`mul_fast`）。slimcc は構造体をいつもメモリに置くが、アドレスを取らないスカラーの局所変数はレジスタ（x21〜x28）に置けるため。128 ビットの小さな操作と `round_mode`・`raise_flags` はマクロ（slimcc はインライン展開をしない）。
    - Pi 5 で slimcc でコンパイルしたもの: add 449 → 75ns、mul 589 → 168ns、div 629 → 497ns（同じソースを GCC -O2 で 17・34・176ns、libgcc の add は 11ns）。QEMU の slimcc 版のカーネルで div 112μs → 約 3μs。
    - 残りの差は slimcc のコード生成（レジスタに置ける変数が 8 個まで、インライン展開がない）による。足し算 1 回は約 470 命令（GCC は約 60）。

## OpenMP（2026-11-15）

- OpenMP（2026-11-15。ユーザーと合意: pthread の次に。コンパイラ（slimcc）に手を入れる）:
  - `cc/omp.inc`（parse.c の終わりで取り込む）: `-fopenmp`（opt_openmp。main.c・libslimcc の SlimccOptions.openmp。`_OPENMP` 201511）のときだけ、preprocess3 が `#pragma omp` の行の字句を TK_PRAGMA の omp からパーサーに渡す（ないときは GCC と同じく読み捨て）。compound_stmt2 で omp_directive。
  - parallel: 文を `static void __omp_fnN(void **ctx)` に切り出す。外の関数の中にいるまま読み（enter_fn_scope の親は今のスコープなので、型・タグ・列挙の名前も見える）、外の関数の局所変数を名前で見つけたら（find_var が関数のいちばん外のスコープの外で見つけた。find_var_past_base）、その変数へのポインタを局所変数に作り、`*ptr` に置き換える（omp_ref。既定の共有）。読み終えたら、ptr = ctx[i] の文を前に置いて emit_text。外の関数には「ctx に &変数 を並べて __monocs_omp_parallel(関数, ctx, スレッドの数, if) を呼ぶ」文を、生成した文字列から読ませる。切り出しの中の切り出しも同じ形でつながる。
  - for: 繰り返しの頭を字句で読み（for (型 VAR = LB; VAR op UB; inc)）、`__monocs_omp_loop_init`・`loop_next`（受け持ちの範囲）・内側の 1 回だけの for で VAR を決めて、元の文をそのまま本体にする字句に書き換える（continue もそのまま効く）。文の終わりは omp_skip_stmt（字句で）。private・firstprivate・reduction は、__typeof__ で影の変数を作る文字列。critical・atomic・single・master・barrier なども文字列に置き換える。
  - ランタイム `os/libc/omp.c`（pthread の関数だけで作る。MONOCS_OMP_LINUX で Linux でも動く）: チーム（作れたスレッドの数で決まる。作ったスレッドは人数が決まるまで待つ）、static・dynamic の分け方、バリア（pthread_barrier）、single、critical のロック、omp.h の関数、omp_lock_t。OS API の表に。`os/api/include/omp.h` を /include に（mkimg.sh）。`run -fopenmp`、compile_flags.txt・Makefile の CFLAGS の -fopenmp（run.c の add_flag、makefile.c）。
  - 不具合（作る途中で直した）: 生成した字句を new_file で作ると、前処理の領域（もう捨ててある）に名前を足して落ちた（pragma の字句のファイルを写して使う）。omp_addf が 512 バイトの入れ物で、長い宣言が切れた。生成した字句の attr_next（alloc_next と同じ場所）が残り、ほかの宣言の属性（noreturn など）が付いて、切り出した関数の本体が消えた（空にする）。cc/Makefile が omp.inc を parse.o の依存に入れていなかった（ir.inc と同じく足した）。
  - 確認（2026-11-15）: make cc-test（2・3 世代目の一致を含む）、openmp.sh、pthread.sh、shell.sh、linuxapi.sh、verify.sh quick（一致）、hwcheck（GCC 版・slimcc 版。openmp を含めて全部 ok）。速さ: primes 47ms・primes_mc 497ms（前と同じ）。hwcheck の slimcc 版で、互換の試験の最初に `nos.py: timed out` が 2 回出た（どちらも結果は ok）。調べた（2026-11-15）: 出たのは HTTP の PUT・HEAD の時間切れ（socket の「timed out」。60・30 秒。シリアルの待ちなら「timeout waiting for」になる）で、どちらも slimcc 版がその hwcheck の最初のカーネルのときの、互換の試験の最初の push（linuxapi.c）。同じ流れ（GCC 版 → slimcc 版、キャッシュが空の状態）を 11 回、push だけを 30 回流して一度も出ず、push はいつも約 0.5 秒。原因はわかっていない。push が失敗しても、実機に前の回のファイルが残っていて試験は ok になっていたので、compat_dev.sh は push の失敗を失敗に数える。nos.py の時間切れの表示に、どの段（connect・PUT send・PUT response・HEAD）で何秒止まったかを出す（次に出たときの手がかり）。
  - 確かめる: `sh tools/test/openmp.sh`（tools/test/openmp/omptest.c: Linux の slimcc -fopenmp + os/libc/omp.c が GCC の -fopenmp（libgomp）と同じ出力（スレッド 1・2・3・既定）、QEMU の Monocs も同じ（17 行））、compat_dev.sh に openmp（実機）。`samples/primes_omp.c`: 実機で 1・2・3 スレッド 1172・585・391ms。

## 並べ替え・ループ・カーネルの中のコンパイラ（2026-11-15〜16）

- 命令の並べ替え（2026-11-15。ユーザーの「GCC の方が速いのはなぜ」から、ユーザーと合意して。`cc/sched.inc`、`-fschedule-insns2`（既定）・`-fno-schedule-insns2`）:
  - 中間表現から出した関数のうち、ループの中のブロック（並び（逆後順）で前に戻る辺の範囲。`ir_hot_blocks`）の出力を取り込み（`ir_sched_begin`・`end`）、基本ブロックの中で Cortex-A53 に合わせてリスト・スケジューリングする（レジスタの割り当ての後。行を並べ替えるだけで、中身は変えない）。区切り（動かさない）: ラベル、ディレクティブ、分岐・呼び出し・ret、表にない命令、sp・x29・x30 を書く命令（割り込みが同じスタックを使うので、sp の下への読み書きを sp を動かす命令の向こうへ出さない）、インラインアセンブリと volatile・アトミックの読み書き（ir_emit_inst が印の行 `\x01`・`\x02` で囲む）。ロードどうしは入れ替え、ストアとは同じ土台（間で書き換えていない）・即値のオフセットで重ならないときだけ。並べ替えた順が同じ模型で速くならなければ元の順のまま。2 命令までの並びは読み解かない。
  - 遅延と同時に出せる組は、実機で測った（`tools/perf/a53lat.c`。ARM は A53 の表を公開していない）: 1 サイクルに 2 つ（ロード・ストアは 1 つ、ldp・stp は 2 サイクル、x の掛け算は 2 サイクルに 1 つ、浮動小数点の足し算・掛け算は 2 つ、積和は 1 つ）。結果はふつうの演算 1、ロード 2（浮動小数点のレジスタ 3）、掛け算 w 2・x 3、浮動小数点 4、積和 8（足す側は 4）、割り算 w 約 11・x 約 19（値が大きいとき）。ロード・ストアの番地・ずらす命令の入力・ずらす側の入力・掛け算の入力は 1 サイクル早く要る。ほかに見つけたこと: 依存のないふつうの演算は 1 サイクルに 2 つ出せる、fabs・fneg も 4 サイクル、内蔵アセンブラに fcsel がない。
  - 効果（実機、同じカーネルで `-fno-schedule-insns2` と交互に）: nbody 5.66 → 4.98 秒（12%）。primes・strhash・samples/primes.c・primes_mc は変わらない（整数・分岐の多いループはブロックが小さく、動かせる命令がほとんどない。ループを回す形を変える（ループの反転・展開）などは別の仕事）。
  - 既定で使う（2026-11-15、ユーザーと合意。コンパイルの 2.5〜3% は、2 回目からはコンパイルのキャッシュでほとんど見えないため）。
  - コンパイルの時間: 最初は関数全体にかけて、実機で 10〜12% 遅くなった（Pi 5 で 12%）。書き出しを fwrite に、2 命令までは読み解かない、元の順がもう最短なら並べ替えない、ループの中だけ、にして実機で 2.5〜3%（`cc -c -o /dev/null` の parse.c 525 → 540M サイクル、codegen.c 791 → 810M サイクル。SD カードへの書き込みの揺れを除くため /dev/null に書いた）、Pi 5 で 2%。
  - 不具合（作る途中で直した）: b.cond の表の項目を if の中の複合リテラルに置き、外で読んでいた（AddressSanitizer で見つけた。出力が実行ごとに変わり、ストアが分岐の後ろに出た）。slimcc に `__builtin_ctzll` がなく、自分をコンパイルできなかった（sch_ctz）。
  - 確認: make cc-test（2・3 世代目の一致、softfp128 の 690 万件、test/ 106 本）、verify.sh（全部。セルフホストの一致、libctest）、shell.sh・pthread.sh・openmp.sh・linuxapi.sh、hwcheck（GCC 版・slimcc 版）。オプションは run・compile_flags.txt・Makefile の CFLAGS・シェルの cc・SlimccOptions の no_schedule。
- ループの最適化（2026-11-15。ユーザーの「ループの反転・展開も」から。`cc/ir.inc`）:
  - 先に手で書き換えた C を実機で測った（`build` の外に残していない。和・積和・ふるいのループ）: 一番効いたのは、ループの中で毎回くり返していた大域の配列の番地の計算（adrp・add）を外に出すこと（和 65.8 → 32.9ms）。反転だけは最初は効かなかったが、原因は SSA を抜けるときに分けた空のブロックで戻りの分岐が 2 つになっていたことで、それを直すと効いた。
  - LICM（`ir_licm`）: 戻る辺から自然ループを見つけ、内側から、副作用がなく止まらない整数の計算・定数・番地で入力がループの外のものを、プリヘッダーへ（前任が条件分岐なら辺を分けて作る）。割り算・浮動小数点・ロード・比較は動かさない。1 ループで 6 個まで。関数の呼び出しを含むループには使わない（退避の要るレジスタが足りず、スタックに逃がしてかえって遅くなった。strhash の main）。
  - 分岐: 中身が分岐だけ（何も出さない命令はあってよい）のブロックを飛ばして先へ直接飛ぶ（`ir_thread`）、落ちる先は間の空のブロックを通った先（`ir_fallthrough`）。
  - 反転（ND_FOR）: 条件を前で 1 回、後ろでもう 1 回。条件の式が小さく、ラベル・文の式・呼び出し・メモリの読み出しを含まないとき（`ir_dup_ok`。メモリを読む条件は、反転すると本体の同じ読み出しを省けなくなり、hash がインライン展開の大きさを超えた）。
  - 展開（`ir_unroll_for`、`-funroll-loops`（既定）・`-fno-unroll-loops`）: `for (...; V op E; V += s)`（V は SSA の符号つきの整数、s と op の向きがそろう、E は定数か書き換えない SSA の変数）で、本体がループ・ラベル・switch・asm などを含まず小さい（40 節点）とき、2 回分ずつ回し、後ろで (V + s) op E だけを調べる。残りは V op E なら 1 回。符号つきのあふれは元でも未定義動作なので、本体の回数は元と同じ。符号なしは展開しない。インライン展開の大きさは、2 か所目以降に出した分を除いて数える（`ir_dup_range`）。
  - レジスタの割り当て（並べ替えのため）: ヒントのない値は、空いたばかりのレジスタを避け、空いてから長いものを選ぶ。ループのある関数では、ほかに空いたばかりのものしかなければ、退避の要るレジスタも新しく使う（`IR_REUSE_GAP`）。並べ替えはどこからも飛んでこないラベルで区切らない（`SCH_FREE_LABEL`）。
  - 効果（実機）: nbody 4.98 → 3.68 秒（並べ替えの前は 5.66）、配列の和 65.8 → 20.6ms、積和 81.8 → 55.6ms、ふるい 1460 → 1377ms、primes（ベンチマーク）4.20 → 4.11 秒、strhash 3.45 → 3.43 秒、samples/primes.c 47 → 45ms、primes_mc 2.366 → 2.371 秒。Pi 5 の bench.sh で nbody 447 → 404ms（GCC -O2 は 300ms）。
  - 全部既定で使う（2026-11-15、ユーザーと合意。ループの計算が 1.3〜3 倍速くなり、コンパイルの増えた分は 2 回目からキャッシュで見えないため）。
  - コンパイルの時間（実機、`cc -c -o /dev/null`）: 並べ替えも含めて、全部入れる前より parse.c 525 → 558M サイクル（+6%）、codegen.c 791 → 856M（+8%）。Pi 5 で自分のソース一式 604 → 644ms。増えた分は、展開・反転でコードが増え、後の全部の段の仕事が増えたため（新しい部分そのものはどれも 1% 未満）。
  - 確かめる: `make cc-test` の 8b（`cc/test-a64/loop_gen.py`: いろいろな型・向き・増やす量・境界・continue・break・return のループ 300 個 × 6 通りの引数を、GCC と同じ結果か。種 4 つ、既定と `-fno-unroll-loops -fno-schedule-insns2`）。確認: make cc-test、verify.sh（全部。セルフホストの一致、libctest）、shell・pthread・openmp・linuxapi、hwcheck（両方）。
- 葉の関数のフレームを省く（2026-11-15。ユーザーの「ほかに GCC との差を縮める方法は」から。`cc/ir.inc` の ir_is_leaf）: 呼び出しになりうる命令（呼び出し・大きな memcpy・memset・TLS・asm・errno のために sqrt を呼ぶ平方根・構造体の引数）がなく、スタックの上の変数・逃がした値・退避するレジスタもない関数は、`stp x29, x30`・`mov x29, sp`・`mov sp, x29`・`ldp` を出さない（GCC と同じ）。slimcc 自身のソースで tokenize.c の 207 関数のうち 156。slimcc 版のカーネルが 7.8KB 小さくなり、その中のコンパイラが実機で約 1.5% 速くなった（parse.c 1016 → 1001M サイクル、codegen.c 1556 → 1529M。省くあり・なしのカーネルを交互に）。Pi 5 では変わらない（順不同に実行するので待ちが隠れる）。perf record -g の呼び出し元は x30 からわかるので、そのまま出る。
  - 先に測ったこと（実機の perf record）: strhash は main（インライン展開した hash）44%・strcmp 29%・printf 12%（strcmp・printf はカーネルの GCC のコード）、nbody は全部 main。どちらも熱いところはインライン展開済みで、葉の省略は効かない。GCC との差が残るのは浮動小数点の計算（Pi 5 の bench で nbody 404 対 300ms。GCC もベクトル化と積和をしないと 444ms だった）。
- slimcc 版のカーネル（中のコンパイラ）を速くする（2026-11-15。ユーザーの「できればすべて Monocs の中で完結したい」から）:
  - 調べ方: 実機で 2 つのカーネルの `perf record -e cycles cc -c -o /dev/null /src/cc/parse.c` を比べた。差の大きいもの: vfprintf（slimcc 版で 2.7 倍）、open_memstream の 1 文字ごとの `__open_mem_put`・`__open_mem_grow`、ir_linear_scan（2.4 倍）、`__slimcc_bitint_mul`。中間表現で扱えず今までのコード生成になる関数を `SLIMCC_IR_WHY=1 make kernel-slimcc` で数えた（カーネル 76 個）。
  - 中間表現で扱うようにしたもの（`cc/ir.inc`）: 配列の代入（局所変数の配列の初期化 `char buf[N] = "..."`。前処理の expand_tokens など 22 関数が丸ごと今までのコード生成だった）、va_arg・va_copy（`ir_va_arg`。gen_va_arg と同じ手順。va_start のある可変長引数の関数そのものは今までどおり。HFA の va_arg も）、`__builtin_add・sub・mul_overflow`（`ir_ckd_arith`。2 つの入力と結果が同じ 32・64 ビットの整数のとき。64 ビットの符号つきの掛け算は除く。それまでは picolibc の fwrite・strtoull が丸ごと今までのコード生成で、`_BitInt` の掛け算を呼んでいた）。レジスタに置いた変数の番地を取る形（`(int){3} = 5`）は内部エラーにせず、今までのコード生成に任せる（配列の代入を扱うようにしたら、test/complit.c で表に出た）。vfprintf は long double を使うので、まだ今までのコード生成。
  - `os/libc/memstream.c`: open_memstream を picolibc のバッファ付きの FILE（stdio-bufio.h の FDEV_SETUP_BUFIO、関数のポインタ）で作り直した（picolibc より先にリンク。third_party は無改造）。4KB ごとに書き出し、fwrite・fputs は memcpy。`tools/test/memstream/mstest.c`（書く・ftell・前に戻って上書き・終わりより先・1MB）が実機で Linux と同じ。
  - `cc/codegen.c` の emit_out: 書式のない文字列は fputs、書式が %s・%c・%d・%i・%u・%x とその l・ll だけなら自分で文字列を作って fwrite（ほかは vfprintf）。出力の .s は 1 バイトも変わらない（前後のコンパイラで比べた）。
  - 効果（実機、`cc -c -o /dev/null`、葉の関数の省略を含む）: slimcc 版 parse.c 1016 → 843M サイクル（-17%）、codegen.c 1556 → 1285M（-17%）。GCC 版 558 → 521M、856 → 804M（-7%）。slimcc 版と GCC 版の差は 1.82 → 1.62 倍。
  - 確かめる: make cc-test の 8c（`cc/test-a64/gccmatch/*.c`: va_arg・あふれの確かめが GCC と同じ結果）。確認: verify.sh（全部）、shell・pthread・openmp・linuxapi、hwcheck（両方）。
  - その続き（2026-11-15）: 実機の命令数で比べると、命令あたりのサイクルは同じ（0.74・0.76）で、slimcc 版は命令が 1.66 倍（命令キャッシュのミスも 2.2 倍）。`perf record -e inst` で多いところを直した:
    - 内蔵アセンブラ（`cc/assembler.c`）が命令の名前を `strcmp` の連なり（196 か所）で判定していて、全部の命令の 12.5% が strcmp だった（GCC 版でも約 2 割）。`MN_IS("add")`（1 文字目が違えば strcmp を呼ばない）に置き換え、表を引くループも同じく。parse_reg は x12・w9・d16 の形を先に自分で読む（strcmp・strtol を呼ばない）。
    - 書式の処理を `cc/strings.c` の slimcc_vformat（%s・%c・%d・%i・%u・%x と l・ll・%% を 1 回でたどる。ほかは知らせて vsnprintf でやり直す）にまとめ、emit_out と、slimcc.h の `#define snprintf slimcc_snprintf` でコンパイラの中の snprintf 全部が使う。出力の .s は変わらない。
    - 効果（実機）: slimcc 版 parse.c 843 → 726M、codegen.c 1285 → 1122M。GCC 版 521 → 450M、804 → 704M。今日の始め（slimcc 版 1016・1556M、GCC 版 558・856M）から、slimcc 版は約 29% 速く、今日の始めの GCC 版の 1.30 倍。今の GCC 版との差は 1.6 倍のまま（同じ改良で GCC 版も速くなった）。
- 機械語を直接作る形への作り替え（2026-11-16。ユーザーと合意: 「コンパイラがアセンブリの文字列を書き、内蔵アセンブラが読み直す」流れを、中間表現の関数について、命令の記録から機械語を直接作る形にする。段階 1: 記録の形、段階 2: 記録から機械語、段階 3: 対応を広げて測る）:
  - 調べたこと: parse.c のアセンブリの文字列（約 790KB）は、中間表現の関数の命令 60%・古いコード生成の命令 13%・ラベル 14%・ディレクティブ 13%。実機の slimcc 版では、内蔵アセンブラ約 14%・文字列を作る約 7%。見込み: 段階 2 までで 1 割強速くなる。
  - 段階 1（済み）: 中間表現の関数の出力を、文字列の流れではなく記録の並び（`cc/ir.inc` の IrRec）にためる。命令は型付きの記録（IRR_INSN: 命令の名前と AOp のオペランド。AO_REG・AO_IMM・AO_SHIFT・AO_COND・AO_TEXT（ラベル）・AO_SYM（"name"・:lo12:・:got:）・AO_MEM（[b, #off]・[b, x, lsl #k]・前置・後置・:got_lo12:）。E0〜E4 で作る）。型付きの補助（ir_srcA・ir_dstA・ir_fsrcA・ir_memop・ir_add_imm・ir_mov_imm・ir_e_symaddr・ir_call_sym・ir_emit_extA・ir_labelA）。文字列の行のまま残したもの（IRR_LINE。emit_out が ir_rec_on のとき ir_rec_text で行に分けて記録する）: ラベル、並べ替えの印、アトミック（cas・xchg）、構造体の語ごとの読み書き（load_gp_exact など）、memcpy・memset、TLS、インラインアセンブリ（本体は output_file に直接書くので、作業用の文字列に受けてから記録に移す。ir_rec_take_side）。関数の終わりに ir_rec_write が書く（ループの中の範囲は sch_lines で並べ替える。今は型付きの記録も文字列にしてから渡す）。途中であきらめたとき・エラーで抜けたときは ir_rec_abort。ao_print は今までの Printftn と 1 文字も違わない文字列を作る（sprintf は picolibc の vfprintf を通るので使わない）。
  - 確かめ方: 書き換えの前のコンパイラと今のコンパイラで、いろいろなファイル（コンパイラ・カーネル・test/・ベンチマーク）の `-S` が 1 バイトも変わらないこと（build/schedwork/cmp_s.sh を使った）。見つけた誤り: 分岐の条件の名前の表が 10 個で、浮動小数点の比較の条件（mi・pl など。cc_name は 15 個）で表の外を読むところだった（_Static_assert を足した）。
  - 速さ: 段階 1 だけでは、記録に写す分だけ遅い（実機 slimcc 版 parse.c 655 → 674M、GCC 版 411 → 422M）。段階 2 で取り返す見込み。
  - 段階 2（2026-11-16）: 中間表現の関数の記録を「かけら」にして、内蔵アセンブラが文字列を経ずに読む。
    - 同じプロセスで .o まで作るとき（opt_direct。libslimcc（Monocs の中のコンパイル）と、Linux のドライバの `-c`（内蔵アセンブラ、-g・-M・-MD などなし。`-fno-slimcc-direct` で今までの道））。関数の出力（ir_rec_write）は、並べ替えた後の順の記録をゾーンの外に写して（frag_make）、アセンブリの文字列には `.slimcc_frag 番号` だけを書く。内蔵アセンブラは、その文で記録を読む（assemble_frag）。
    - よく出る命令（mov・movz・movk・movn、ldr・str の仲間、ldp・stp、add・sub・adds・subs（即値・:lo12:・シフトなしのレジスタ）、cmp・cmn、adrp、b・bl・b.cond・cbz・cbnz、ret、sxt*・uxt*）は、記録から直接組み立てる（frag_insn。オペランドの文字列を作って読まない。組み立ての本体は文字列の道と共有: enc_ldst_mem・enc_ldstp_mem・enc_addsub_immv・enc_mov_imm・emit_bitfield）。ほかの型付きの記録はオペランドごとに文字列にして assemble_insn へ、文字列の行（ラベル・インラインアセンブリなど）は文に分けて読む（assemble_chunk。インラインアセンブリは 1 行に ; で複数の文を書ける）。
    - 文字列の道と同じ結果にするため: codegen.c の peep_redunt_jmp（「b L」のすぐ後のラベルに L があれば消す）を、かけらの記録にも同じようにかける（frag_peep_jmp。かけらの中は文字列の探索から見えないため）。Linux のドライバでは、関数は構文解析の中で出力されるので、opt_direct は parse の前に決める（最初は codegen の前に立てていて、かけらの道を通っていなかった。比べた結果がすべて同じだったのは、両方とも文字列の道だったため。比べる試験は、かけらの道を通っていることも確かめる）。
    - 確かめ方: `build/schedwork/cmp_o.sh`（cc/ で。コンパイラ・test/・ベンチマーク・カーネルの一部など 111 ファイルの .o が、かけらの道と `-fno-slimcc-direct` で 1 バイトも変わらない）、make cc-test、verify.sh（Monocs の中のセルフホストのビルド（かけらの道）が Linux 上のビルド（カーネル・picolibc は -MMD なので文字列の道）と一致）。
    - 速さ（Pi 5、slimcc の 5 ファイルの -c）: 文字列の道 408〜413ms → かけら 373〜378ms（約 8.5%）。
    - 速さ（実機、`perf -e cycles cc -c -o /dev/null`、3 回の最小）: slimcc 版 parse.c 674 → 599M、codegen.c 1051 → 935M（段階 1 の後から約 11%、段階 1 の前の 655・1022M から約 9%）。GCC 版 422 → 380M、666 → 602M。slimcc 版と GCC 版の差は 1.58 倍。
    - 確認: cmp_o.sh（111 ファイル）、make cc-test、verify.sh（全部。セルフホストの一致、gen2、libctest）、shell・pthread・openmp・linuxapi、hwcheck（GCC 版・slimcc 版）。
  - 段階 3（2026-11-16）: かけらの対応を広げ、実機の perf record で目立つところを直した。出力は変わらない（`build/schedwork/cmp_s.sh` で HEAD のコンパイラと -S が同じ、cmp_o.sh で .o が同じ）。
    - かけら: 256 バイトまでの構造体のコピー・0 埋め（IR_MEMCPY・IR_MEMZERO）を型付きの記録に（-S の `[x, #0]` を変えないよう、0 でも #0 を書く番地の形 AOM_OFF0）、`add`・`sub` の `#N, lsl #12`、ラベルだけの行は文として読まずに定義する。残る文字列の道は、codegen.c で全体の約 2%（cset・レジスタの lsl・mul など）。
    - 確保: ir_grow は前の中身を写す部分を 0 にしない（ir_alloc_nz）、記録の配列は関数をまたいで使い回す（ir_rec_reserve。コンパイルの終わりに ir_pool_forget で忘れる）、記録の文字列の塊・ir_cse の chain も 0 にしない、ir_cse の使っていない配列を消した。
    - ir_load_elim: ブロックの出口の表は使った分だけ持つ（前は 1KB の表を丸ごと写し・0 にしていた）、表がいっぱいのときは窓を進めるだけ（前は毎回 64 個をずらしていた）。
    - レジスタの割り当て: 生存区間は作る間は逆の順に持ち最後に 1 回並べ直す（前は先頭に足すたびに全体をずらしていた）、ir_covers・ir_next_intersection は終わった区間を飛ばす（rcur）、free_until は使うレジスタの組の分だけ決める、退避の要るレジスタかを表で引く（ir_callee_tab。ヒントの相手のレジスタは組に入っているかを ir_order_tab で確かめる）、ビット集合の番号は de Bruijn の表で（ir_ctz）。
    - ラベルの文字列を snprintf を通さずに作る（ir_label）。内蔵アセンブラの記号の表は、文字列の長さとかけらの記録の数から大きさを見込んで最初から確保する（hashmap_reserve。何度も作り直していた）。
    - 速さ（実機、段階 2 の後 → 段階 3）: slimcc 版 parse.c 599 → 534M、codegen.c 935 → 834M（約 11%）。GCC 版 380 → 339M、602 → 538M。今日の始め（段階 1 の前: slimcc 版 655・1022M、GCC 版 411・652M）から、slimcc 版は約 18% 速い。slimcc 版と GCC 版の差は 1.57 倍。
    - 残りの時間（slimcc 版、perf record）は広く散らばっている: レジスタの割り当て（ir_linear_scan 4%・ir_intervals 2%）、名前の表（fnv_hash・get_entry 5%）、字句解析、中間表現の各段。
  - その続き（2026-11-16。ユーザーの「もう少し続けて縮めることできる？」から）:
    - コンパイラの中: トークンに名前のハッシュを覚える（Token の hash。詰め物の 4 バイト。tok_hash・hashmap_get2h。マクロ・キーワード・変数のスコープごとの表を引くたびに FNV を計算し直していた。位置・長さを書き換える所（UCN の変換、EOF・印のトークン）で 0 に戻す）、equal は 1 文字目が違えば strlen を呼ばない、equal_ext は snprintf で `__名前__` を作らない、アセンブラの tmp_format は slimcc_vformat で、ディレクティブの名前は 2 文字目で外す（DIR_IS）、かけらの並び（frag_order）を使い回す、open_memstream は 4KB の入れ物を 0 にしない（os/libc/memstream.c）。
    - slimcc の出すコード（slimcc 版のカーネルの中のコンパイラが速くなる。出力は変わる）:
      - switch: case の範囲が 5 個以上なら、下端の順に並べて二分探索（ir_switch_tree）。前はいつも上から順に比べていた（50 個なら平均 25 回）。試験は make cc-test の 8d（`cc/test-a64/switch_gen.py`: 型・端の値・範囲・default の有無・落ちる流れの switch 300 個 × 種 4 つを GCC と比べる）。
      - TLS の番地: スレッドポインタを別の命令 IR_TP（mrs tpidr_el0）にし、番地は TP + 変数のオフセット（local-exec は :tprel_hi12:・:tprel_lo12_nc: の add 2 つ、initial-exec は GOT から x17 に読んで足す）。CSE で関数の中の mrs が 1 つにまとまり、LICM でループの外に出る。前は変数を使うたびに mrs・add・add・mov の 4 命令を x0 で作り、ループの中でもくり返していた（カーネルの slimcc は状態がすべて TLS）。IR_TLSADDR は葉の関数の判定から外した。
      - 葉に近い関数（関数を呼ばず、x0〜x7 を作業用に使う命令（CAS・XCHG・インラインアセンブリ・memcpy・構造体の引数）がない。ir_low_ok）では x1〜x7 も割り当てる（ir_alloc_order_low。x0 は番号 0 が「なし」なので使わない）。引数 k は xk にだけ置け、空いていれば xk のまま使う（mov なし）。ほかの値は引数を全部取り出した後に始まるものだけ。前は小さな葉の関数（fnv_hash など）でも x19〜 を使い、入口と出口で保存・復元していた。
      - どこからも飛んでこず、前から落ちてもこないブロック（分岐を飛び越すようにして使われなくなった辺）を出さない。slimcc 版のカーネルが 31KB 小さくなった。
    - 速さ（実機、`perf -e cycles cc -c -o /dev/null`、3 回の最小）: slimcc 版 parse.c 534 → 490M、codegen.c 834 → 775M（約 8%）。GCC 版 339 → 327M、538 → 523M。slimcc 版と GCC 版の差は 1.57 → 1.50 倍。今日の始め（slimcc 版 655・1022M）から slimcc 版は約 25% 速い。内訳（slimcc 版の parse.c）: コンパイラの中の改良 534 → 523M、switch 523 → 515M、TLS 515 → 501M、x1〜x7 501 → 498M、届かないブロック 498 → 490M。
  - さらに続き（2026-11-16。ユーザーの「お願いします」から。slimcc の出すコード）:
    - 型による別名の判定（strict aliasing。GCC・clang の -O2 と同じ。`-fno-strict-aliasing` で切る。run・compile_flags.txt・Makefile の CFLAGS・シェルの cc・SlimccOptions の no_strict_aliasing）: 読み書きに型の組（ir_tbaa: 大きさの同じ整数（符号は問わない）、ポインタ、float、double。char・_Bool・ビットフィールドなどは 0 で何とでも重なる）を付け、組の違うものは重ならないとみなす（ir_may_alias。土台が同じ読み書きは前の判定が先なので、共用体の読み替え・`*(int *)&f` のような同じ局所変数の読み替えは今までどおり）。GCC 版のカーネルも picolibc も GCC の -O2・-O3（strict aliasing あり）で作っているので、コードはこの規則を前提にしている。
    - ループの外への読み出しの移動（ir_licm_load）: 番地がループの中で変わらず、ループの中に重なりうる書き込み・アトミック・errno を書く sqrt・インラインアセンブリの出力がなく、必ず読める番地（局所変数・TLS・弱くない大域変数）か、ループを出るまでに必ず通るブロックの読み出し。呼び出しを含むループは今までどおり何も動かさない。
    - 下位 32 ビットだけを使う拡張（mov になる）は、元の値と同じレジスタをヒントにする（int の引数を写す mov が消える）。
    - 直した不具合（今日の変更で表に出た）: 添字が定数 0（xzr、番号 31）の番地を、文字列にする ao_print が表の外を読んでいた（`-S` と `-MMD` の付いたカーネルのビルドで落ちた。かけらの道は xzr として正しく組み立てていた）。検査付き（ASan・UBSan）のコンパイラで、コンパイラ・test/・カーネルの一部の -S・-c を通して見つけた前からの未定義動作 2 つ（長さ 0 の memcpy に NULL、ビットフィールドのマスクの符号つきのシフト）も直した。
    - 試験: `cc/test-a64/gccmatch/alias.c`（許される別名と、外に出してはいけない読み出しを GCC の -O2 と比べる。make cc-test の 8c）。手引き（docs/programming-guide.md）に strict aliasing を書いた。
    - 速さ（実機、slimcc 版）: parse.c 490 → 486M、codegen.c 775 → 764M（1% 前後）。出すコードの細かい直しは、1 つあたり 0.2〜1% まで小さくなった。
- 同じ文字列リテラルを 1 つにまとめる（2026-11-16。ユーザーの依頼。`cc/parse.c` の string_literal_var）: 同じ関数の中（FuncContext の strlits）と、関数の外どうし（file_strlits）で、要素の型（種類・大きさ・符号）と中身のバイト列が同じ文字列リテラルは同じ変数にする（GCC と同じく同じ番地。.rodata なので書き換えられない）。関数をまたいではまとめない（関数の中の文字列はその関数の静的な局所変数で、関数と一緒に出力され、使われない関数は出力しないため）。試験 `cc/test-a64/gccmatch/strlit.c`（GCC と比べる）。シェルの "HOME"・"HOME" + 4 は、まとめなくても動く形に直したまま。

## その続き（2026-11-15〜16）

- さらに続き（2026-11-15）: `is_setjmp_call`（codegen.c）が名前に setjmp を含むかで見ていて、is_setjmp_call を呼ぶ ir_funcall・gen_funcall まで setjmp を呼ぶ関数とみなし、今までのコード生成にしていた（前の _ を除いて決まった名前と比べる、GCC と同じ）。ir_gen_fn は setjmp の部分と本体（ir_gen_fn_body）に分けた。内蔵アセンブラはよく出る命令（mov・movz・ロード・ストア・ldp・stp・b・bl）を最初に処理し（NEON の判定と長い連なりを通らない。どれも前のほうでは扱わない名前なので結果は同じ）、NEON の判定は名前が合ったときだけ最初のオペランドを読み解く。中間表現の確保の塊を関数をまたいで使い回し、切り出すたびに使う分だけ 0 にする（ir_pool。Monocs の中ではゾーンの free が何もしないので、関数ごとに新しい塊を calloc していた）。効果（実機）: slimcc 版 parse.c 726 → 679M、codegen.c 1122 → 1063M。GCC 版 450 → 420M、704 → 667M。
- その次（2026-11-16）: 内蔵アセンブラの assemble_text は文の途中で特別な文字（改行・;・"・/）の手前までをまとめて写し、split_operands はオペランドを写さず元の文字列の中で区切る（呼び出し元はどれも写した文字列を渡す）。slimcc_vformat は書式のない部分と %s をまとめて memcpy（実機では差が見えない）。ir_optimize の 3 回の最適化は、1 回まわして中間表現の指紋（ir_fingerprint）が変わらなければ止める（出力は同じ。試したファイルの .s が 1 バイトも変わらない）。効果（実機）: slimcc 版 parse.c 679 → 655M、codegen.c 1063 → 1022M。GCC 版 420 → 411M、667 → 652M。時間の内訳（slimcc 版、perf record の関数を大まかに分けた）: 中間表現の最適化・割り当て・並べ替え 34%、構文解析・型など 20%、前処理・字句・表 14%、内蔵アセンブラ 14%、C ライブラリ・確保 12%、出力 7%。
- 試して戻したもの（2026-11-16）: fnv_hash を 8 バイトずつ混ぜる形（コンパイラの名前はほとんど 8 バイトより短く、わずかに遅くなった）。
- 試して戻したもの: 葉の関数では退避の要るレジスタを新しく使わない（fnv_hash の入口と出口の退避が減るが、コンパイルは速くならず、配列の和のループが 20.6 → 28.4ms に遅くなった）。
- 試して見送ったもの: インライン展開の大きさ（IR_INLINE_SIZE 12）。カーネルを作るときだけ変えて（カーネルの中のコンパイラの仕事は同じ）比べると、8 は 1% 遅く、20・30・40 はどれも約 3% 速いだけ（カーネルは 20 で 4% 大きい）。既定を変えるとアプリ・自分のコンパイルの仕事も増え、全体では 9% 遅くなった（最初はこれを混ぜて測ってしまい、大きくすると遅くなると見誤りかけた）。カーネルのビルドだけ変えるにはセルフホストのビルドにも渡す仕組みが要るので、3% のために入れない。ループの展開を切ったカーネルも、速さは変わらない（723 対 728M）。

## OpenMP の target と GPU（2026-12-04）

- OpenMP の target のその次（2026-12-04。ユーザーの「お願いします」= 残っていた 3 つ）:
  - int・unsigned → float を C と同じ丸めに（qg_i2f）: QPU の itof は 0 の方向へ切り捨てる（実機で確かめた。資料にない）ので、大きさを 24 ビットに偶数への丸めで丸めてから itof、2^31 以上は半分にして 2 倍、0xffffff80 以上の unsigned は 2^32。ループの変数（I・X・Y）はそのまま itof し、red のビット 24 でランタイムが |値| < 2^24 を確かめる（マンデルブロ集合が遅くならないように）。float → unsigned（qg_f2u）は 2^31 以上なら引いてから。
  - ばらばらの番地への書き込みで、16 の番地が 4 バイトずつ上がっていれば 1 回の 16 語の DMA（elem_num * 4 + 要素 0 の番地 と比べる。r5rep で要素 0 を配る）。
  - 命令の並べ替え（qg_schedule）: 特別なレジスタ・分岐とその後ろの 3 命令・ラベルで区切った塊ごとに、依存（regfile は 2、アキュムレーターは 1 命令後、前が読む所を書くのは同じ命令でもよい、フラグ）を守ってリスト・スケジューリングし、add の側と mul の側を 1 命令にまとめる（組めるかは qpu_asm で 1 行ずつ確かめる）。regfile の A・B を付け直す（qg_regfiles: 近くで add と mul に分かれる演算が読むレジスタを、ループの深さで重みを付けて違う側へ。1 つの命令が一緒に読むものは組にして動かし、小さな即値・elem_num と読むものは動かさない）。分岐の遅延を埋める（qg_fill_delay: brr.anynz -, L の後ろの 3 つの nop に L の先頭を写して先をずらす。写せるのは、ループを出た後で読む前に書き直すアキュムレーター（道をたどって確かめる）と .ifnz の書き込み）。一時のアキュムレーターは r1〜r3 を順に使う（同じものの使い回しが依存を作るため）、2.0f * x は x + x。全体が組み立てられなければ元のまま。SLIMCC_QPU_NO_SCHED・NO_REGFILE・NO_DELAY で切る。
  - 実機: マンデルブロ集合 33.4 → 29.3（並べ替え）→ 27.7（regfile・2x）→ 23.6 ms（遅延。CPU 3 コアの 14.3 倍、アセンブリの qpu_mandel.c は 23 ms）。int の割り算の試験 193 → 159 ms。target.c に unsigned-to-float・int-to-float・float-to-unsigned・scatter-run（実機で 30 項目が CPU と合う）。
- OpenMP の target の続き（2026-12-04。ユーザーの「お願いします」= 残っていた 4 つ全部）:
  - 同じ計算を 2 回しない（cc/omp_qpu.inc の qg_cse_*）: 本体の木に 2 回以上出る、変数と定数だけの + - * を決まったレジスタに置く。入力の変数への代入で無効、if の合流は両方の道で有効なもの、ループは頭で有効だったものを後ろの戻りの前に計算し直す。SLIMCC_QPU_NO_CSE=1 で切る。マンデルブロ集合 34.9 → 33.6 ms。
  - int・unsigned の * / %: * は 16 ビットずつに分けて mul24 を 3 回（qg_mul32。mul24 は下 24 ビットどうしの積の下 32 ビット、シフトは下の 5 ビット（-16 で 16）: どちらも実機で確かめた。資料にない）。/ と % は float で商を少し小さめに見積もり（1 - 2^-19 を掛ける）、残りでもう 1 回、最後に 1 つ足す（qg_udiv）。商が 2^31 以上は ftoi があふれる（実機: でたらめな値）ので半分にして 2 倍、割る数が 2^31 以上は 0 か 1。符号ありは絶対値で割って符号を付け直す。定数の割る数は逆数を定数に、2 のべき乗はずらす。実機で 1,680 万回の割り算（乱数、いろいろな大きさ）が CPU と全部同じ。あわせて regfile の一時の値も使い終わったらすぐ返す（qg_consume。長い式でレジスタが足りなかった）。
  - 読み書きを速く: 読むだけの配列（1 回目で書かなかったもの）は TMU1 で読み、塊の始めに受け取って次の塊の分を頼む（ばらばらの番地の読み出しは TMU0）。書くだけの配列（読まず、条件なしで書くもの）は VPM に batch（2〜4）塊ためて 1 回の DMA（UNITS、STRIDE = 歩幅 - 64）で書き出す（qg_flush）。書き出しの終わりは次に VPM に書く前まで待たない。VPM の行: 読み込み qpu_num、書き出し 12 + qpu_num * 4 から 4 行。実機: 読むだけ 1.6 → 1.8 GB/s、書くだけ 0.36 → 0.66 GB/s、28 演算の多項式 17.0 → 6.2 ms（CPU 3 コア 42.3 ms）。ランタイムは、TMU で読む配列（red のビット 16〜23）・ばらばらの番地の配列と書く配列の範囲が重なれば CPU で（TMU のキャッシュは同じ実行の中の書き込みを見ない）。試して戻したもの: QPU ごとに続いた範囲を受け持つ（速さは同じか遅い）。選び方を TARGET_MIN_ITERS 8192・TARGET_OPS_PER_MEM 2 に。
  - ばらばらの番地への書き込み P[添字] = v（qg_scatter）: 値を VPM の行に書き、16 の要素ごとに番地のベクトルを回して（`v8min x, r0, r0 ; rot 16 - e`）要素 0 にし、1 語の DMA（X = e）で書く。動いていない要素は捨てる場所（ランタイムのスタックの 64 バイト）へ。ポインタは map(tofrom: P[lo:len]) が要る。遅い（10 万個で 27 ms）ので、1 回を読み書き 16 回と数える。アセンブラに `; rot N`・`; rot r5`（mul の入力は r0〜r3 だけ）。shape のビット 30〜31 が数。
  - 試験: tools/test/openmp/target.c に int-div・int-rem-mul・unsigned-div・unsigned-rem-mul・int-div-const・scatter・scatter-if（実機の ./target gpu で 25 項目が CPU と合う）、tools/qpu/errors.txt に rot の誤り。
- OpenMP の target の段階 3（2026-12-04。段階 5 の後に）: ばらばらの番地からの読み出し P[添字]（添字は要素ごとに違う int）を TMU で（cc/omp_qpu.inc の qg_gather。続いた番地にならない添字は qg_index が QG_INDEX_MSG で断り、読み出しならここへ）。添字を 4 倍して配列の先頭のバスアドレス（ユニフォーム）に足し、tmu0_s に書いて `nop ; ldtmu0` で r4 に 16 個。動いていない要素は 0 番目を読む。ARM のキャッシュは、配列なら sizeof、ポインタなら map(to: P[lo:len]) の範囲で書き出す（なければ CPU。OpenMP でも GPU に渡す範囲は map で書く決まり）。V3D の TMU のキャッシュは qpu_execute が毎回消している。書き込み（scatter）はまだ。ランタイムは shape のビット 26〜29 が数、args に配列ごとに 3 つ（先頭・範囲の始め・大きさ）。あわせて: omp_clauses が map の項目を覚える（OmpClauses の map_name・map_lo・map_len）。`#pragma omp` の行のマクロを展開する（cc/preprocess.c の omp_expand_line。#pragma の行を残す段で。前は展開せず、map(to: p[0:N]) や num_threads(N) の N が残った。OpenMP の決まりでは展開する）。実機: target.c の gather・gather-int（外の配列・map のポインタ・if の中・逆の順）が GPU で合う。
- OpenMP の target の段階 5（2026-12-04。ユーザーの「すべてお願いします」）: float の /・sqrtf・fabsf・fminf・fmaxf を GPU に（cc/omp_qpu.inc の qg_sfu・qg_recip・qg_sqrt・qg_call）。/ は SFU の 1/x を Newton 法で 1 回直し、q = a * r を残り（q += r * (a - b * q)）で直す。2 のべき乗の定数で割るのは逆数の掛け算（同じ答え）。sqrtf は SFU の 1/√x を Newton 法で直し、s = x * y を残り（s += y/2 * (x - s * s)）で直す。負の数は NaN、±0 はそのまま。実機（100 万個）: / は 2 ulp まで（0 ulp 65%）、sqrtf は 1 ulp まで（0 ulp 89%）。直す前は sqrtf が 4 ulp を超え、負の数でも値を返していた。0 で割ると NaN（C は inf）。target.c に div-sqrt・min-max、CPU だけの例は int の割り算に。
- OpenMP の target の段階 4（2026-12-04。ユーザーの「段階4からお願いします」。段階 3（ばらばらの番地の読み出し）は飛ばした）: cc/omp_qpu.inc を書き直した。要素ごとのマスク（-1・0）で変数・配列への書き込みを条件付きに（.ifnz）し、if・else・?:・比較（int は max(a,b) != a、unsigned は符号のビットを反転してから、float は fsub.setf の N・Z）・!・&&・||、for・while・do（回っている要素がなくなるまで回る。break・continue はマスク 2 つ: まだ回っている要素とこの回を続ける要素）。本体の変数は置き場所のレジスタ（SSA ではない）、一時のレジスタは文ごとに返す。配列の番地・外の変数・定数・reduction は 1 回目で見つけ、2 回目の生成の前に先に取る（1 回目のように見つけた順に取ると、前の一時の値と同じレジスタになり、ループで戻ると壊れた）。reduction（+ * min max & | ^）は要素ごとに初めの値から計算し、終わりに QPU ごとに 16 個の途中の値を書き出して、ランタイムがまとめる。private は本体の変数と同じ。collapse(2)（OmpClauses の collapse）: 内側は 0 から W まで、要素に x を並べ、x >= W なら x -= W・y += 1（norm）、GPU は lcm(16, W) の倍数の要素を受け持ち、済ませた行の数を返す。添字は 1 次式で調べる（qg_lin: P[i + c]、P[y * W + x + c]。c は定数か外の int の変数。args に (void *)((P) + (c)) を渡す）。ランタイムの __monocs_omp_target に red と inner（W）を足した。本体にループがあれば計算が多いとみなす（GPU を選ぶ）。あわせて直した前からの不具合: 文の式の子の節に型が付いていないことがある（add_type を呼ぶ）、parse.c の free_parsed_tok が OpenMP のつなぎ替えた字句の並びの終わりを越えて NULL を読んでいた（検査付きのコンパイラで見つけた。どの parallel for でも起きうる）。実機: target.c の 14 項目（if・loops・reduction・collapse を足した）が GPU で CPU と合う、samples/omp_mandel.c（C で書いたマンデルブロ集合、640×480・256 回）GPU 61.6 ms・CPU 3 コア 338 ms（5.5 倍）→ 命令を詰めて 34.9 ms（9.7 倍。アセンブリの qpu_mandel.c は 23 ms）。詰め方（2026-12-04）: 一時の値はアキュムレーター r1〜r3（使ったらすぐ返す。qg_consume）、`t = 式` は式の命令の書き先を直接 t に（条件付きも。qg_retarget）、定数は小さな即値（-16..15、1.0..128.0、1/256..1/2。B の読み出しの枠）、int の変数は A、for・while は条件を後ろでも調べて戻る（分岐 1 つ）。残る差は、条件と本体で同じ掛け算を 2 回すること（共通部分式の除去がない）。確かめ: openmp.sh（Linux・QEMU は CPU で GCC と同じ）、cc-test、verify.sh quick。
- OpenMP の target（2026-12-04。ユーザーと合意: GPU を自動で使う形として「印（#pragma omp target）を付けたループを、Monocs が GPU と CPU のどちらで動かすか決める」。人の印なしの完全な自動はしない（丸めが黙って変わる、安全に回せるループを見抜けない）。段階: 1. 構文を読んで CPU で動かす（済み）、2. 簡単なループを QPU に（済み）、3. ばらばらの番地の読み出し・if、4. 回数の違う入れ子・reduction、5. sqrtf・割り算）: 段階 2（済み、2026-12-04）: cc/omp_qpu.inc（qg_compile: 本体の字句を写して使わない木に読み、P[i] の読み書き・外の変数・float の + - *・int の演算・変換を QPU のアセンブリにし、cc/qpu_asm.c（= lib/qpu/qpu_asm.c を取り込む。コンパイラの新しいファイル。cc/Makefile・Makefile の SLIMCC_SRCS・COMPILER_ID_SRCS・cc-test・mksrc.sh に足した）で機械語に）、omp.inc の omp_target_loop（機械語を static の配列に埋め込み、__monocs_omp_target が済ませた数だけ parallel for の下端をずらす。omp_lb_done）、os/libc/omp.c の __monocs_omp_target（GPU か CPU かを決める: 4096 回より少ない・読み書き 1 回あたり演算 5 個より少ないと CPU、OMP_TARGET_OFFLOAD、MONOCS_OMP_REPORT。GPU は 16 の倍数まで、QPU 12 個、dc civac、カーネルの qpu_open・qpu_execute を直接）。QPU の float は正しく丸めない（1 回で約 1 ulp。資料に記述なし、実機で測った）。速さ（2^20 個）: x*2+1 GPU 18.6・CPU 5.7 ms、28 演算 17.3・42.3 ms（GPU は 16 個ずつの DMA の待ちで決まる。まとめて読み書きするのが次の改良）。確かめ: tools/test/openmp/target.c（openmp.sh で Linux・QEMU は CPU で GCC と同じ、compat_dev.sh で実機の ./target gpu が CPU と合う）、cc-test、verify.sh quick（一致）。段階 1 は cc/omp.inc の omp_directive の target（繰り返しを分ける語があれば omp_parallel = parallel for、parallel だけなら parallel、ほかは文をそのまま。data は文、enter・exit・update は何もしない。map などの節は読み捨て）、os/libc/omp.c に omp_get_num_devices（0）・omp_is_initial_device など。あわせて直した前からの不具合: 節の `shared(x)`・`default(…)` などの読み飛ばしが skip_paren に「(」から渡していて「unterminated list」で止まった、`#pragma omp parallel` の次の行の for を parallel for と取り違えていた（行の頭の for は文。omp_is_for）。確かめ: openmp.sh（target と上の 2 つを足した。19 行が GCC と同じ）、make cc-test、verify.sh quick（一致）。

## エラーの表示（2026-12-03）

- コンパイルのエラーの表示を GCC と同じ形に（2026-12-03。ユーザーと合意:「形と文まで」。複数のエラーを続けて出すのは見送り（構文解析の立ち直りが大きい仕事で、つられたエラーも出やすい））: `FILE:LINE:COL: error: 文`、行番号付きの行と `^~~`（トークンの長さ）、直し方の案の行（cc/tokenize.c の verror_at。桁は表示の幅で 1 から、タブはタブのまま揃える）。warn_tok は warning、notice_tok は note。「;」「)」「]」「}」が足りないとき（skip_tk・comma_list）、次のトークンが行の頭なら前のコードの終わり（空白・注釈・前処理の行を飛ばす。prev_code_end）を指して `expected ';' before 'X'` と「;」（error_expected）。ファイルの終わりは `expected '}' at end of input`。名前の打ちまちがいは近い名前（編集距離、3 文字以上、長さの 3 分の 1 まで。変数・関数・構造体のメンバー）、宣言のない標準の関数は足りないヘッダー（cc/parse.c の header_of）、引数の数の誤りは関数の名前と引数の数。ヘッダーがないときの -l の案内は印の後の note（error_tok_trailer）。試験は make cc-test の 15（cc/test-a64/diag/*.c と *.expect。作り直すのは diag/update.sh）。verify.sh（全部一致）。

## _Complex（2026-12-11）

- _Complex（複素数。2026-12-11。ユーザーと合意:「その案でお願いします」）:
  - コンパイラ（`cc/complex.inc`、parse.c の終わりで取り込む）: `float`・`double`・`long double` の `_Complex`（`__complex__` も。`_Complex` だけは double）を、中では「要素の型の 2 つのメンバー（実部・虚部）の構造体」（type.c の complex_type。Type の is_complex。base は使わない: base はポインタ・配列の印）として持つ。AAPCS64 の HFA と同じ形なので、引数・戻り値・可変長引数・構造体の中の置き方がそのまま GCC と同じ（コード生成は複素数を知らない。中間表現にも手を入れていない）。
  - 演算は型を決めるとき（type.c の _add_type → cx_lower）に実部・虚部の式に書き換える: `+ - * / == !=`、単項の `- + ~`（`~` は共役。GNU の拡張）。書き換えた節は CxVal（前に動かす式・実部・虚部）を Node の cx に覚え、外側の演算はそれを直接使う（内側の結果の一時変数は局所変数の並びから外す。cx_drop_res）。コード生成には `({ 前の式; r.re = 実部; r.im = 虚部; r; })`。変数でない複素数の式は一時変数に 1 回だけ入れる（副作用は 1 回）。変換（new_cast → cx_convert: 実数・整数・bool との間、精度の違う複素数どうし）、代入（assign_cast）、`?:` の型合わせ（usual_arith_conv → cx_common_type）、複合代入（arith_assign → cx_arith_assign: `p = &左辺; *p = *p 演算 右辺`）、`__real__`・`__imag__`（左辺値なら構造体のメンバー。`__real__ z = 1` が書ける）、`__builtin_complex`（picolibc の CMPLX）、虚数の定数（`2.0i`・`1.5fi`・`1.0iL`。tokenize.c の convert_pp_number が convert_pp_imag_ok のときだけ読む: `#if` などでは誤り）。`__STDC_NO_COMPLEX__` は定義しない。整数の複素数（`_Complex int`）・`_Imaginary`・`z++` はない（`++` は規格でも実数だけ）。
  - 掛け算・割り算は GCC と同じく、両方が複素数（と実数 ÷ 複素数）なら `__mulsc3`・`__muldc3`・`__multc3`・`__divsc3`・`__divdc3`・`__divtc3`（附属書 G の inf・NaN の扱い）、片方が実数なら成分ごと。関数の外（大域・静的な変数の初期化子）は一時変数を作れないので式だけを覚え、cx_write_const が計算する（複素数どうしの `*`・`/` は long double で計算して丸めるので、GCC（MPC で正しく丸める）と最後の 1 ビットが違いうる）。
  - 実行時の関数（`cc/rt/complex.c`。slimcc 版のカーネル・セルフホストの RT_SRCS。GCC 版は libgcc）: libgcc（GCC 14）の機械語を逆アセンブルして、手順・定数・積和（fma）の使いどころを合わせた（掛け算は積を別々に丸める、double の割り算は GCC 12 からのずらす手順と積和、float の割り算は double で積和、long double は積和なし）。
  - picolibc の libm/complex（72 ファイル）も slimcc でコンパイルする（tools/picolibc/build.py の EXCLUDE を空に。third_party は無改造）。OS の表に 69 の関数（`clog10` は GNU の拡張なので API_EXT）と 6 つの実行時の関数。カーネルは GCC 版 1,608 → 1,650KB、slimcc 版 1,835 → 1,915KB。
  - あわせて直したもの（前からのもの）: 内蔵アセンブラが `.quad -9223372036854775808`（-0.0 の double）で INT64_MIN を符号反転していた（検査付きのコンパイラで見つけた）、tools/slimcc/cmp_s.sh と cc/test-a64/bench.sh が qpu_asm を足した後から動いていなかった。
  - 確かめる: make cc-test の 8c（gccmatch/complex.c: 81 行が GCC とビットまで同じ。中間表現あり・なし、検査付き）と 8g（cc/test-a64/complex/: rt_test.c で cc/rt/complex.c（GCC・slimcc でコンパイル）が libgcc と 30 万回 × 6 関数で同じ、abi_*.c で GCC と slimcc の呼び合い 4 通り、math.c で glibc の `<complex.h>`）、`sh tools/test/complex/run.sh [KERNEL|hw]`（QEMU・実機。compat_dev.sh の 14: 上の 81 行、cxops.c（* / 20 万回の結果の指紋）、呼び合い、cmath.c（picolibc の関数が glibc と 10 桁で同じ。37 行））。複素数を使わないコードの出力は変わらない（cmp_s.sh）。
  - 確認（2026-12-11）: make cc-test、verify.sh（全部。セルフホストの一致、gen2、libctest）、QEMU で complex/run.sh（標準・GCC 版）。実機（試しの起動で入れ替え）で complex/run.sh hw と compat_dev.sh すべて ok、速さは前と同じ（primes 44ms・primes_mc 494ms）。実機の /usr/src/kernel を新しくし、実機の上で作り直した libc.a（1,065 個。59 秒）・kernel8.img（16 秒）が Linux 上のビルドと SHA-256 で一致。

## 出すコードの改良（2026-11-26〜27。細かくは slimcc-codegen.md）

- slimcc の if 変換（2026-11-26。docs/slimcc-codegen.md の 8）: 値を選ぶだけの小さな分岐を csel に（cc/ir.inc の IR_SELECT・ir_if_convert）。実機で予測できない分岐のループ 396 → 186ms、カーネルの中のコンパイラは 0.6% 遅い。試験 select_gen.py（cc-test の 8e）、verify.sh（全部一致）。
- slimcc: .o を書くときに記号ごとに名前の表を引かない（2026-11-27。docs/slimcc-codegen.md の 26。AsmSymbol の rel_named）: 実機 0.7% 速い。.o は変わらない、verify.sh（全部一致）。
- slimcc: 内蔵アセンブラの行き先の記号を引き直さない（2026-11-27。docs/slimcc-codegen.md の 25。Fixup の symp）: 実機 0.6% 速い。.o は変わらない、verify.sh（全部一致）。
- slimcc: 小さな省き（2026-11-27。docs/slimcc-codegen.md の 24。ir_mark_sqrt は平方根のある関数だけ、置き換えがないうちは入力をたどらない）: 実機の codegen.c 0.35% 速い。出すコードは変わらない、verify.sh（全部一致）。
- slimcc: 局所変数の場所を順に比べない（2026-11-27。docs/slimcc-codegen.md の 23。ir_mem2reg は二分探索、ir_slot は変数に覚える）: 実機の codegen.c 2.1% 速い。出すコードは変わらない、verify.sh（全部一致）。
- slimcc: 結果の変わらない段を省く（2026-11-27。docs/slimcc-codegen.md の 22。LICM の後の ir_dce、各回の ir_dominators）: 実機の codegen.c 1.1% 速い。出すコードは変わらない、verify.sh（全部一致）。
- slimcc のコンパイラの中を軽くする続き（2026-11-27。docs/slimcc-codegen.md の 21）: ir_mark_low32 を後ろから、ir_fixup は片付けていない置き換えがあるときだけ。実機の codegen.c 1.0% 速い。出すコードは変わらない、verify.sh（全部一致）。
- slimcc のコンパイラの中を軽く（2026-11-27。docs/slimcc-codegen.md の 20）: ir_cleanup の phi を探すループを phi でない命令で止める、ir_dce を後ろからたどる。実機の codegen.c 2.2% 速い。出すコードは変わらない（cmp_s.sh）、verify.sh（全部一致）。
- slimcc: 冗長な読み出しの除去で同じ回の置き換えを反映（2026-11-27。docs/slimcc-codegen.md の 19。ir_load_elim）: 実機 0.8% 速い。verify.sh（全部一致）。
- slimcc: 局所変数の配列の b[i] を [番地, i] に（2026-11-27。docs/slimcc-codegen.md の 18。ir_fold_addresses）: 実機の codegen.c 0.6% 速い。verify.sh（全部一致）。後置の番地の形は見送り。
- slimcc: 書き込みの前の拡張を省く（2026-11-27。docs/slimcc-codegen.md の 17。ir_simplify の IR_STORE）。速さは変わらず、少し小さく。17 に GCC 版との差の残りと次の候補（誘導変数の強度の削減・後置の番地の形）。
- slimcc: switch のビットの表（2026-11-27。docs/slimcc-codegen.md の 16。ir_switch_bits。行き先 3 つまで・幅 64 まで）: コンパイラ自身は変わらず、文字の分類の switch で実機 7.5% 速い。試験 switch_gen.py の shared、verify.sh（全部一致）。
- slimcc: switch の表引き（2026-11-27。docs/slimcc-codegen.md の 15。ir_switch_table・IR_SWTAB、内蔵アセンブラの .word A - B）: 実機で 0.4% と小さい。試験 switch_gen.py を広げた、verify.sh（全部一致）。
- slimcc の中間表現のコード生成を分けた（2026-11-27。ユーザーの「将来違う CPU を使う場合に備えたい」から）: ir.inc（ターゲットに依存しない）、ir_a64.inc（AArch64 のレジスタ・呼び出し規約・即値）、ir_a64_emit.inc（AArch64 の命令を出す）。出すコードは変わらない（cmp_s.sh・cmp_o.sh）。残る AArch64 の前提と、別の CPU を足すときの見込みは docs/slimcc-codegen.md の 0.1。
- slimcc: 定数の計算の直し（(x + c1) + c2 のまとめ、負の即値、定数の掛け算をずらす命令に、4 バイトの読み出し・戻り値を広げない。2026-11-27。docs/slimcc-codegen.md の 14。GCC 版と関数ごとの命令の数を比べて見つけた）。試験 gccmatch/arith_imm.c、verify.sh（全部一致）。
- slimcc: 退避の要るレジスタを stp・ldp で 2 つずつ、memcpy のある関数でも x0〜x5 を値に（2026-11-27。docs/slimcc-codegen.md の 12 の続き・13）: 実機のカーネルの中のコンパイラ約 1.3% 速い。verify.sh（全部一致）。
- slimcc: 呼び出しのある関数でも x0〜x7 を値に（2026-11-27。docs/slimcc-codegen.md の 12。IR_X0・ir_fixed_hints・ir_par_move）: 命令の数 約 10% 減、実機のカーネルの中のコンパイラ 3〜4% 速い。試験 gccmatch/parmove.c、verify.sh（全部一致）、QEMU の試験、実機の compat_dev.sh と Lua の公式テスト。
- slimcc: a && b を cmp・ccmp に、1・0 を選ぶ csel を cset に（2026-11-27。docs/slimcc-codegen.md の 11。ir_ccmp_chain）。試験 ccmp_gen.py（cc-test の 8f）、verify.sh（全部一致）。
- slimcc: 1 ビットを見る分岐を tbz・tbnz に（2026-11-27。docs/slimcc-codegen.md の 10）: 32KB を超える関数では飛び越す形に直す（ir_relax_tbz）。試験 gccmatch/tbz.c、verify.sh（全部一致）。
- slimcc: 引数の定数を x0〜x7 に直接作る（2026-11-27。docs/slimcc-codegen.md の 9。cc/ir.inc の ir_arg_const）: 命令の数 約 2% 減、実機のカーネルの中のコンパイラ約 1% 速い。verify.sh（全部一致）。

## 全体の見直しと、その後（2026-12-22〜）

- コンパイラ（cc/）の全体の見直し（2026-12-22。ユーザーの依頼「重複や使われていないコードは整理してメモリリークもチェック、複雑な部分はシンプルに、1 ファイル数百行に」。カーネルの見直しと同じ）:
  - 分けたファイル: **この文書のこれより前の記録にある ir.inc・codegen.c・assembler.c・parse.c などの関数は、今は分けたファイルにある**（対応の表は docs/slimcc-codegen.md の 0.1、どのファイルに何があるかは `*_int.h` の頭）。.inc はなくなった。slimcc.h は slimcc_tok・ast・type・asm・opts.h を順に読む。rt/softfp128.c は比較・変換を softfp128_conv.c に。新しいファイルは wildcard で拾われる（cc/Makefile・Makefile・mksrc.sh）。rt/ だけは RT_SRCS と mksrc.sh に足す。
  - 長い関数も役割ごとに分けた。130 行を超えて残るのは、短い case の並び（_add_type・ir_emit_inst1・gen_expr2・ir_scan_addr）だけ。
  - 確かめ方: 分ける前のコンパイラと、test/ と自分のソースなどの -S・.o・エラーの文（2,160 通り）、オプション 147 通り、GPU の機械語が 1 バイトも変わらないことを、1 組ごとに比べた。
  - 速さ: slimcc で作った slimcc は、命令の数が 0.4% 増えた（ファイルをまたぐインライン展開がないため）。
  - 見つけて直したもの: rt の long double → 整数の変換に未定義動作（INT64_MIN の符号の反転）があり、GCC でコンパイルした版だけ、ファイルを分けたら libgcc と違う答えになった（slimcc 版は前から正しい）。符号なしの引き算に。セルフホストのイメージ（make sdimage-self）は、C ライブラリとカーネルの両方を作ると 64MB では足りず「build failed」になったので 128MB に。
  - 実機（2026-12-22、試しの起動で入れ替え。0.1.5+28）: カーネルの中のコンパイラの速さは前と同じ（同じソースで front 342 → 343M、back 441 → 441M サイクル）、primes 44ms・primes_mc 494ms、compat_dev.sh すべて ok、実機の上で作り直した libc.a・kernel8.img が Linux 上のビルドと一致。
  - セルフホストのカーネルのビルドは、見直しで一度遅くなった（実機で 17〜18 → 26〜28 秒。cc/ のファイルが 17 → 137 に増え、1 ファイルごとの頭の分が効いた）。同じ日に縮めた（実機でカーネル 13.6〜15.8 秒、C ライブラリ 64 → 31 秒。QEMU のカーネルは 53 → 32〜37 秒。コンパイラの速さ front 343 → 241M・back 441 → 341M サイクル。0.1.5+31 を入れて compat_dev.sh すべて ok、できたものは Linux 上のビルドと一致）:
    - `_BitInt`・`__int128` の補助の関数（slimcc_headers/include/bitint_builtins）を、要る書き方があるときだけ読む（cc/preprocess.c の needs_bitint_builtins。字句の名前で見る。このときキーワードはまだ TK_IDENT）。前はいつもコンパイルして捨てていて、空のファイルのコンパイルの 9 割だった（Pi 5 で 10.9M → 0.95M 命令、printf だけのプログラム 18.5M → 8.8M）。**_BitInt の型ができる書き方を足したら、この一覧と cc/test-a64/bitint_use.sh（cc-test の 8h）にも足す**。
    - OS の関数 `monocs_cc_cache(on)`（os/slimcc/cmd.c）: on の間、読んだヘッダーと字句を monocs_cc の間で使い回す。main（コア 0）から呼び、アプリが終われば（止められても）捨てる。tools/selfhost/build.c・buildlibc.c が使うので、**/usr/src/kernel を新しくする前に、monocs.h とカーネルを入れ替える**。
    - 字句の記録（cc/tok_file.c の TokRecs）は規格（c17・gnu17・c23 など）ごとに持つ。前は GNU のキーワードを使うかを見ておらず、ロックなしで書きかけを見うる作りだった。
    - slimcc.h から、一部のファイルだけが使うシステムのヘッダー（glob.h・sys/wait.h・unistd.h など）を外した。
    - あわせて直した不具合: `(double)(x * v)`（x は __int128）のような定数でない式が「unimplemented cast」の誤りになった（cc/parse_evalfp.c）。
  - 気をつけること: slimcc はファイルをまたいで展開しないので、よく呼ぶ小さな関数はヘッダーの static inline に（ir_inline.h など）。
- コンパイラの性能の続き（2026-12-22。ユーザーの希望）: 字句解析・前処理を軽くした（docs/slimcc-compile-speed.md の 7。実機でコンパイルが 9〜19% 速い）、二乗の和の sqrt の errno の確かめを省く（docs/slimcc-codegen.md の 30。実機の nbody 4%）、Linux の `slimcc -g` の行番号の不具合（cc-test の 8i）。実機は 0.1.5+37、compat_dev.sh すべて ok、実機で作り直した libc.a・kernel8.img は Linux 上のビルドと一致。
  - さらに続き（同じ日。docs/slimcc-codegen.md の 31）: 小さな float の構造体をメンバーごとの値に、定数の割り算・余りを掛け算とずらしに（cc/ir_div.c）、回転を ror に、整数の積和を madd・msub に。Pi 5 でレイトレーシング 4.3 倍・割り算 3.6 倍・ライフゲーム 1.9 倍速い。試験は cc-test の 8j と gccmatch/hfa_sroa.c。verify.sh（全部一致）。実機（0.1.5+39）: レイトレーシング 2.9 倍、割り算のベンチマーク 16%、SHA 9% 速い（A53 の割り算は値が小さいと速いので、Pi 5 ほど効かない）、compat_dev.sh すべて ok。続けて（同 32）、umull・umaddl、負にならない値の割り算、別々の大域変数は重ならない、読み直しをループの外へ。GCC のコードを実機で動かして比べる `tools/slimcc/gccbench.sh`（どこを直すかは実機での差で決める）。さらに（同 33）、`if (A && B) x = y;` を csel に、選んだ番地を読み直さない（ir_load_pre）、分岐で負でないとわかる sqrt の確かめを省く（ヒープ 176 → 147、レイトレーシング 44 → 41。試験は cc-test の 8k）。さらに（2026-12-23、同 34）、効いていなかった always_inline を直し、ループから呼ぶ小さな関数を展開、入口と出口で sp を 1 回だけ動かす小さなフレーム、浮動小数点の結果・引数を v0〜v7 のまま使う（base64 80 → 65、数式 117 → 110。試験は 8l・8m）。
- 浮動小数点の計算（2026-12-23、docs/slimcc-codegen.md の 36）: レジスタを割り当てる前の並べ替え（ir_presched.c）、同じ計算をまとめる（丸めモードを変えうる呼び出しをまたがない）、積和にまとめるのを後で、となりへの書き込みを stp に（volatile はまとめない）、2 のべき乗の割り算を掛け算に、`noinline` を効くように。実機で nbody 1.08 → 1.01 倍・FFT 1.65 → 1.03 倍・マンデルブロ集合 1.28 → 0.97 倍（GCC -O2 比）。**前からの不具合（12-19 の公開版にもある）を直した**: 入れ子のループで、値が決まる前の計算をループの外に出すことがあった（gccmatch/licm_nest.c）。試験は cc-test の 8o・8p。
- コンパイラ自身の速さ（2026-12-23、docs/slimcc-compile-speed.md の 8）: GCC で作った版と関数ごとに命令の数を比べて、差の集まっていた所を直した。`*p = (T){...}` を写す先に直接書く（ir_literal.c）、条件が頭にあるループの頭を終わりに置く（ir_rotate_loops）、構造体の写しを ldp・stp で、名前の表・名前の読み取り・コメントの読み飛ばし。slimcc で作った slimcc の命令が 6〜7% 減、実機（0.1.5+62）のコンパイルは 2〜3% 速い。試験は cc-test の 8q。
- 文字列をたどるループ（2026-12-23、docs/slimcc-codegen.md の 37）: `while (*p)` の反転（cc/ir_rotate.c）、入れ子の if を ccmp と csel 1 つに、csinc・csinv・csneg。実機の strops 1.62 → 1.00 倍、qsort 1.09 → 1.04 倍（GCC -O2 のベクトル化なし比）。試験は cc-test の 8r。続けて（同 38）、n % 10 を msub に、`while (v)` の分岐を 1 つに、回数の決まった小さなループを全部開く（cc/ir_unroll_full.c）。実機の divmod 1.39 → 1.06 倍、life 1.23 → 0.26 倍。試験は 8s と gccmatch/divmod_loop.c。光線の計算（同 39）: ループを持つ static の関数の 1 か所だけの展開、浮動小数点の計算をループの外へ。ray 1.24 → 1.05 倍。試験は 8t。SHA-256 の形（同 40）: ずらした添字のポインタ・bic・写しの置き場所。sha 1.07 → 0.92 倍。試験は 8u。並べ替え（同 41）: 読むだけのループを挟んだ読み直しを省く・足したばかりの添字で読む条件。qsort 1.04 → 0.92 倍。試験は 8v。桁を取り出すループ（同 42）: 2 回分ずつ回し、(v/10)/10 を v/100 に。divmod 1.06 → 0.77 倍。試験は 8w。光線（同 43）: まっすぐ続くブロックをつなぐ・if の後の小数の計算を前に寄せる。ray 1.05 → 0.88 倍。試験は 8x。連結リスト（同 44）: 逆順 1.14 → 0.90 倍、探す 1.04 → 0.99 倍（20 万個のリストはメモリの速さで決まり 1.02 倍のまま）。試験は 8y。FFT（同 45）: a[X + h] に書いた後の a[X] の読み直しを、h が 1 以上とわかれば省く。fft 1.01 → 0.84 倍。試験は 8z。malloc・free の近道と、アセンブリのある小さな static の関数の展開（同 46・47。cpu_id など。ロックが速くなる）。20 万個のリストのたどる部分は、メモリの速さの下限の近くと確かめた。
- コンパイラ（cc/）の 2 回目の見直し（2026-12-24。ユーザーの依頼。12-22 の後に増えた分）: 600 行を超えていた 7 つを含む 12 のファイルを分け（対応は docs/slimcc-codegen.md の 0.1）、.c はいちばん長いもので約 530 行。重複（インラインアセンブリの壊すレジスタの読み取り・ELF の番号・GPU の番地の分け方・記録の書き出し・領域の塊・if 変換の後始末・ブロックの並びなど）を 1 つにし、使われていない欄（x86 の名残）とマクロを消し、ir_vectorize と if 変換の長い関数を分けた。
  - 確かめ: 元のコンパイラと、604 のファイル × 9 通りのオプション（中間表現あり・なし、-g、OpenMP と GPU、前処理だけ、エラーの文など）の出力がすべて同じ。slimcc で作った slimcc の命令の数も同じ（0.1% 減）。リークの試験（cc-test の 16）で増えるものなし。
  - 見つけて直した不具合（前からのもの）: コンパイルのキャッシュ・実行ファイルの読み込み（asm_save.c）で、メモリが足りないと NULL に書いて落ちた（-fanalyzer の指摘から）。NULL を返す形にし、確保を 1 か所ずつ失敗させる確かめを cc-test の 16 に足した。-fanalyzer の残りの指摘は、誤検出か、小さな確保（つなぐときの表など）の失敗を見ていないもので、そのまま。
  - 気をつけること: `make -C cc slimcc-leak` のように -f を付けずに作ると GNUmakefile の -flto が効き、差し替えた malloc が使われずに落ちる。`make -f Makefile CFLAGS="-O2" slimcc-leak`（run.sh と同じ）で作る。
- slimcc: 大きさが定数の小さな memcpy・memset・memmove・memcmp を命令に、整数と浮動小数点の読み替えを fmov に、使わなくなったフレームを取らない（2026-12-25。docs/slimcc-codegen.md の 48。cc/ir_libc.c）: raylib を測っていて、`memcpy(&v, p, 8)` が関数呼び出しだとわかったことから。実機の memops 273 → 58M サイクル（GCC -O2 は 52）、ほかのベンチマークは変わらない。verify.sh（全部一致）。
- Quake を物差しに、コンパイラを速くした（2026-12-28。ユーザーの提案。docs/slimcc-codegen.md の 51）: `GAME=quake sh tools/slimcc/gamebench.sh gcc new=cc/slimcc-monocs`（DOOM の doombench.sh から改名）。demo2 の計算が毎秒 170.8 → 195.7 コマ（GCC -O2 は 197.1）。浮動小数点の計算・v0〜v7・fcsel・型とメンバーによる重なりの判定・ポインタの差・int の添字。
  - **前からの誤ったコードを 2 つ直した（公開中の 0.1.12 にもある）**: `s->next->arr[1]` の形と、共用体を別の型のメンバーで書いた後に、古い値を使うことがあった（gccmatch/alias_struct.c）。書き込みを前へ動かす段では、型だけで「重ならない」と決めない（ir_may_clobber）。
  - 遊んでいる間の待ち（perf wait、160×50 の窓、USB の ssh）: 毎秒 72 コマで、待ちのほとんどは ssh の送信と次のコマ待ち。カーネルの引っかかりは、始まりの SD カードの最大 18ms だけ。
