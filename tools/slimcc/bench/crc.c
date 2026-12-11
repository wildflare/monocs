// slimcc の出すコードの速さを測るベンチマーク: CRC-32 の表引き（ビットの演算と読み出し）（tools/slimcc/appbench.sh）
#include <stdio.h>
#include <stdint.h>
static uint32_t tab[256];
int main(void){for(uint32_t i=0;i<256;i++){uint32_t c=i;for(int k=0;k<8;k++)c=c&1?0xedb88320^(c>>1):c>>1;tab[i]=c;}
static unsigned char buf[1<<20];for(int i=0;i<(1<<20);i++)buf[i]=i*7+(i>>8);
uint32_t c=~0u;for(int r=0;r<40;r++)for(int i=0;i<(1<<20);i++)c=tab[(c^buf[i])&255]^(c>>8);printf("%08x\n",~c);return 0;}
