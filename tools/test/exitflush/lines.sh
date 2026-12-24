for m in return exit _exit thread race fdopen many memstream append append nest; do ./ef $m; echo "$m rc $?"; done
for f in return exit atexit _exit thread fdopen mem append closed parent; do echo "-- $f"; cat ef_$f.txt; done
cat ef_many*.txt | sort | uniq | wc -l
