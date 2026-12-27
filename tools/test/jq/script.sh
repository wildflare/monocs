# jq のコマンドとしての使い方（run.sh が Linux と Monocs で動かして比べる）
export TZ=JST-9 LANG=C.UTF-8 LC_ALL=C.UTF-8
r() { "$@"; echo "rc $?"; }
cat > a.json <<'J'
{"name":"札幌","temp":-3.5,"days":[{"d":1,"rain":0.25},{"d":2,"rain":0},{"d":3,"rain":12.75}],"id":12345678901234567890,"n":null,"ok":true}
J
printf '1 2 3\n"x"\n[1,{"a":2}]\n' > many.json
printf 'one,1\ntwo,2\n三,3\n' > t.csv
printf '{"a":1,}' > bad.json
echo '# 注釈
def twice: . * 2; [.days[].d | twice]' > prog.jq
echo ==1; r jq . a.json
echo ==2; r jq -c '.days | map(select(.rain > 0) | .d)' a.json
echo ==3; r jq -r '.name, .temp, .n, .ok, .id' a.json
echo ==4; r jq '.days | map(.rain) | add / length' a.json
echo ==5; r jq -S --tab . a.json
echo ==6; r jq --indent 1 -c -s . many.json
echo ==7; r jq -C -c . a.json
echo ==8; r jq -f prog.jq -c a.json
echo ==9; r jq -n --arg x 'あ"b' --argjson y '{"k":[1]}' '$x, $y.k[0], $ARGS.named'
echo ==10; r jq -n '$ARGS' -c --args a 'b c'
echo ==11; r jq -R -c 'split(",") | {(.[0]): (.[1]|tonumber)}' t.csv
echo ==12; r jq -R -s -c 'split("\n") | length' t.csv
echo ==13; r jq -e .none a.json
echo ==14; r jq -e .n a.json
echo ==15; r jq . bad.json
echo ==16; r jq '.name + 1' a.json
echo ==17; r jq . no-such-file.json
echo ==18; r jq '.[' a.json
echo ==19; r jq -n '"bye\n" | halt_error(3)'
echo ==20; r jq -r '.days[] | [.d, .rain] | @tsv, @csv, @sh' a.json
echo ==21; r jq -r '.name | @uri, @base64, (@base64 | @base64d), @json, @html' a.json
echo ==22; r jq -n '1700000000 | todate, (gmtime | mktime), strftime("%A %d %B %Y"), strflocaltime("%H:%M %Z"), (localtime | .[3])'
echo ==23; r jq -n '"2026-12-27T01:02:03Z" | fromdate, (strptime("%Y-%m-%dT%H:%M:%SZ") | mktime)'
echo ==24; r jq -c '[.name | explode, length, utf8bytelength, ascii_downcase]' a.json
echo ==25; r jq -n -c '"foo bar 札幌市 baz12" | [match("\\w+"; "g").string], sub("(?<x>\\d+)"; "<\(.x)>"), test("幌")'
echo ==26; r jq -n -c '[1/3, 1e1000, 0.1+0.2, 3.0, 1e17, 100000000000000000000, -0, 5e-324, 1.7976931348623157e308]'
echo ==27; r jq -n -c '[(1,2,5|sqrt), (2|pow(.;10)), (1|exp10), (2|gamma), (3|j0), (10|significand), (7|frexp), (2.5|round), (100|log2)]| map(if type=="number" then .*1e9|round/1e9 else . end)'
echo ==28; r jq -c 'to_entries | map(.key), (from_entries | keys_unsorted), paths' a.json
echo ==29; r jq -c --stream . many.json
echo ==30; r jq -n -c '[limit(3; range(10))], [recurse(if . < 3 then .+1 else empty end)], (reduce range(100000) as $i (0; . + $i))'
echo ==31; r jq -c 'input_filename, input_line_number' a.json many.json
echo ==32; r jq -n -c '[inputs]' many.json
echo ==33; cat a.json | r jq -j '.name, "\n"'
echo ==34; r jq -c '.days |= sort_by(-.rain) | .days[0].d, (.days | group_by(.rain > 1) | length)' a.json
echo ==35; r jq --unbuffered -c '.ok, .n' a.json
echo ==36; r jq -n '$ENV.TZ, env.LANG'
echo ==37; r jq -n -c '[splits("a, b,c"; ", *")?], ("a, b,c" | [splits(", *")]), ("x" * 3), ([3,1,2] | sort, min, max, index(1))'
echo ==38; r jq -n -c 'try error("だめ") catch ., (.a.b.c = 5), ([1,[2,[3]]] | flatten), ({} | .["k"] //= 7)'
echo ==39; r jq --nosuch . a.json
echo ==40; r jq -n '[range(200000)] | map(. * 3) | add'
