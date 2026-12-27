// iperf3 を Monocs でコンパイルするときに、すべてのファイルの頭で読む（tools/bench/fetch.sh の compile_flags.txt）。
// iperf3 のソースは変えない。
//   pthread_cancel: Monocs にはない。iperf3 が呼ぶのは、スレッドに終わる印（sp->done）を付けた直後だけで、送る側は
//   次の 1 回で終わる。受ける側は届くのを待ち続けるので、そのソケットの受信をやめて起こす（sp はどの呼び出しの場所にもある）
#include <pthread.h>
#include <sys/socket.h>
#include <unistd.h>
#define pthread_cancel(thread)  ((void)(thread), sp->sender ? 0 : (shutdown(sp->socket, SHUT_RD), 0))
#define setsid()                (-1)        // iperf3 -D（裏で動かす）だけが使う
