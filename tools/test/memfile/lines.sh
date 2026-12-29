# シェルのパイプ・$(...)・ヒアドキュメント。bash でも同じ出力
printf 'b\na\nc\n' | sort | head -2 | tr a-z A-Z
echo "[$(echo x; echo y | cat)]"
cat <<EOF | grep two
one
two
EOF
seq 1 30000 | wc -c
seq 1 60000 | tail -1
x=$(seq 1 20000); echo ${#x}
{ echo a; echo b | cat; echo c; } | wc -l
echo $(echo $(echo deep | cat) | cat)
printf abc | (cat; echo def) | cat
sh -c 'echo in | cat | cat'; false | true; echo $?
{ echo a; echo b | cat; echo c | cat; } | cat | cat
(echo 1 | cat; echo 2 | cat | cat) | wc -l
for i in 1 2; do echo $i | cat; done | cat
f() { echo f | cat; }; f | cat; { f; f; } | f
