# Monocs の中で流す（run.sh から。sh leak.sh 組）。t NAME コマンド: 3 回暖めてから 10 回繰り返し、前後のカーネル用の
# ヒープを出す。進み具合は画面（/dev/tty）に
t() {
    name=$1; shift
    echo "- $name" > /dev/tty
    for i in 1 2 3; do "$@" > /dev/null 2>&1; done
    ./kheap $name; 
    for i in 1 2 3 4 5 6 7 8 9 10; do "$@" > /dev/null 2>&1; done
    ./kheap $name
}
syntax() { cc -c -o /tmp/x.o bad.c; run bad.c; run nofile.c; }
build() { cc -c -o /tmp/x.o ok.c; cc -o /tmp/x ok.c; run -DX=1 ok.c; }
edit() { echo "int main(void) { return $i; }" > /tmp/e.c; run /tmp/e.c; }
subst() { x=$(echo a | cat); y=$(ls /usr/bin | head -3); (cd /tmp; export A=$i); }
nested() { sh -c './killed exit; ./killed crash; echo $(sh -c "ls /")'; }
files() { mkdir -p /tmp/d; for k in 1 2 3 4 5; do echo $k > /tmp/d/$k; done; cat /tmp/d/*; mv /tmp/d/1 /tmp/d/9; rm -r /tmp/d; ls /nofile; }
service() { svc start ok_svc.c; svc stop ok_svc; svc start nofile.c; svc start bad.c; }
folder() { run fold; run -lnolib ok.c; ( cd fold; make ); }
debugger() { run -g killed.c crash; echo 'break main
run
bt
next
quit' | run -d ok.c; }
case $1 in
1)
    t base true
    t exit ./killed exit
    t crash ./killed crash
    t timeout timeout 1 ./killed spin
    t files files
    t subst subst
    t nested nested
    t perf perf record -n 3 ./killed exit
    t service service
    t net run http_get.c 127.0.0.1 80 /
    ;;
2)
    t syntax syntax
    t build build
    t edit edit
    t folder folder
    t debugger debugger
    t report cc --report ok.c
    ;;
3)
    for p in linuxapi eptest untest sptest duptest pthtest omptest; do t $p ./$p; done
    ;;
esac
