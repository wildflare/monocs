// 小さな memcpy・memcmp と読み替え（docs/slimcc-codegen.md の 48）
#include <stdio.h>
#include <string.h>
#include <stdint.h>
static uint8_t buf[1<<16];
static uint32_t rd32(const uint8_t*p){uint32_t v;memcpy(&v,p,4);return v;}
static uint64_t rd64(const uint8_t*p){uint64_t v;memcpy(&v,p,8);return v;}
__attribute__((noinline)) uint64_t hash(const uint8_t*p,int n){uint64_t h=n;for(;n>=12;n-=12,p+=12){h=(h^rd64(p))*0x9E3779B97F4A7C15ull;h=(h^rd32(p+8))*31;}return h;}
__attribute__((noinline)) float fabsum(const float*p,int n){float s=0;for(int i=0;i<n;i++){uint32_t u;memcpy(&u,p+i,4);u&=0x7fffffff;float f;memcpy(&f,&u,4);s+=f;}return s;}
typedef struct{uint8_t k[16];int v;}E; static E tab[256];
__attribute__((noinline)) int find(const uint8_t*k){for(int i=0;i<256;i++)if(!memcmp(tab[i].k,k,16))return tab[i].v;return -1;}
__attribute__((noinline)) void put(uint8_t*d,uint32_t v){memcpy(d,&v,4);}
int main(void) {
  for (int i = 0; i < 1 << 16; i++) buf[i] = i * 7 + (i >> 8);
  for (int i = 0; i < 256; i++) { memcpy(tab[i].k, buf + i * 3, 16); tab[i].v = i; }
  uint64_t h = 0;
  for (int i = 0; i < 400; i++) h += hash(buf + (i & 7), 60000);
  int r = 0;
  for (int i = 0; i < 6000; i++) r += find(buf + (i & 255) * 3);
  float s = 0;
  for (int i = 0; i < 200; i++) s += fabsum((float *)buf, 8000) > 1;
  for (int i = 0; i < 2000000; i++) put(buf + (i * 5 & 0xfff), i);
  printf("%llx %d %g %d\n", (unsigned long long)h, r, s, buf[77]);
}
