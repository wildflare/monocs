// Ctrl-C が、アプリの終わりと重なったとき: コンソールに Ctrl-C を入れて、止められる（次のタイマー割り込み）前に自分で
// 終わる。割り込みは止めないので、まれに先に止められることもある（どちらでも、シェルの行はそこで止まる）
//   late        入れて、すぐ終わる
//   late nest   system() の子がそうなったとき（親は続き、子のシェルの行は止まる）
#include <monocs.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(int argc, char **argv)
{
    if (argc > 1 && !strcmp(argv[1], "nest")) {
        int r = system("./late; echo bad-nest");
        printf("nest-parent %s\n", r ? "stopped" : "ok");
        return 0;
    }
    monocs_console_input("\003", 1);
    return 0;
}
