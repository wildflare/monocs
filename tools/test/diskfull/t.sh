cd /root/test
cc -o full full.c
mkdir /root/many
seq 1 20000 > /root/big.txt
sha256sum /root/big.txt > /root/big.sum
for c in echo cat cp tee sort sed seq printf head mv uniq xxd sha256sum; do $c < /dev/null > /dev/null 2>&1; done
echo old > /root/keep.txt
touch /root/x.txt /root/y.txt /root/z.txt /root/g.txt /root/raw.txt /root/system.txt /root/child.txt /root/a.txt /root/b.txt /root/s.txt /root/u.txt /root/h.txt     # 作れても中身を書けない場合
echo START
./full fill
for a in unchecked exit status checked raw system; do ./full $a > /root/$a.txt; echo "$a: $?"; done
echo hi > /root/x.txt; echo "echo: $?"
echo hi >> /root/x.txt; echo "echo append: $?"
env > /root/x.txt; echo "env: $?"
history > /root/x.txt; echo "history: $?"
cat big.txt > /root/x.txt 2> /dev/null; echo "cat: $?"
cat /root/big.txt > /root/x.txt; echo "cat: $?"
cp /root/big.txt /root/y.txt; echo "cp: $?"
echo tee | tee /root/z.txt; echo "tee: $?"
echo hi > /root/new.txt; echo "new file: $?"
sort -o /root/s.txt /root/big.txt; echo "sort: $?"
sed -i s/1/2/ /root/big.txt; echo "sed: $?"
uniq /root/big.txt /root/u.txt; echo "uniq: $?"
xxd /root/big.txt /root/h.txt; echo "xxd: $?"
sha256sum -c /root/big.sum; echo "big.txt is as before: $?"
seq 1 200000 | tail -1; echo "pipe: $?"
{ echo a; echo b; } > /root/g.txt; echo "group: $?"
echo screen; echo "screen: $?"
echo null > /dev/null; echo "null: $?"
./full
echo END
rm /root/fill
echo back > /root/x.txt; echo "after: $?"; cat /root/x.txt /root/keep.txt
