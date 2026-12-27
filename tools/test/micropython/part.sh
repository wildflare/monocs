# 試験を順に動かして、出力と終了の値を並べる（Linux と Monocs のシェルで同じもの）: sh part.sh DIR MICROPYTHON LIST
# LIST は「t フォルダ ファイル オプション...」の行（split.py）
D=$1; MP=$2
export MICROPYPATH=".frozen:$D/extmod_lib:$D/unittest"
t() {
    dir=$1; f=$2
    shift 2
    cd "$D/$dir"
    echo "=== $dir/$f"
    timeout 120 $MP "$@" "$f" < /dev/null 2>&1
    echo "--- $?"
}
. "$3"
