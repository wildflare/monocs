#include <stdio.h>
#include <time.h>
#define DECL(p) void p##saxpy(float*,const float*,float,int); void p##fadd(float*,const float*,const float*,int); void p##dscale(double*,const double*,double,int); \
 void p##iadd(int*,const int*,const int*,int); int p##isum(const int*,int); int p##idot(const int*,const int*,int); int p##imax(const int*,int); \
 void p##u8avg(unsigned char*,const unsigned char*,const unsigned char*,int); unsigned p##u8sum(const unsigned char*,int); void p##u8xor(unsigned char*,const unsigned char*,int); \
 void p##i2f(float*,const int*,int); float p##fdot(const float*,const float*,int); \
 void p##blend(unsigned char*,const unsigned char*,const unsigned char*,int,int); void p##s16gain(short*,const short*,int,int); int p##u8max(const unsigned char*,int); \
 int p##countc(const char*,int,char); void p##thresh(unsigned char*,const unsigned char*,int,int); void p##relu(float*,const float*,int); int p##sumpos(const int*,int); void p##mm(float*,const float*,const float*,int); \
 void p##gray(unsigned char*,const unsigned char*,int); void p##bgr(unsigned char*,const unsigned char*,int); void p##v2add(float*,const float*,float,int); \
 void p##ijk(float*,const float*,const float*,int); void p##fir(float*,const float*,const float*,int);
DECL(s_) DECL(g_) DECL(v_)
#define N 4096
static _Alignas(16) float fx[N], fy[N], fz[N]; static _Alignas(16) double dx[N/2], dy[N/2]; static _Alignas(16) int ix[N], iy[N], iz[N];
static _Alignas(16) unsigned char bx[N], by[N], bz[N]; static _Alignas(16) short sx[N], sz[N]; static volatile long sink;
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e9 + t.tv_nsec; }
#define T(call) ({ double best = 1e18; for (int k = 0; k < 7; k++) { double a = now(); for (int r = 0; r < 40; r++) { call; } double d = now() - a; if (d < best) best = d; } best / 40; })
#define ROW(name, n, S, G, V) { double s = T(S), g = T(G), v = T(V); printf("%-7s slimcc %5.2f  gcc %5.2f  gcc-vec %5.2f cyc/elem  slim/vec x%.1f\n", name, s / n, g / n, v / n, s / v); }
int main(void) {
  for (int i = 0; i < N; i++) { fx[i] = i; fy[i] = i * 2; ix[i] = i * 7919 % 1000; iy[i] = i; bx[i] = i; by[i] = i * 3; sx[i] = i * 7; }
  ROW("saxpy", N, s_saxpy(fz,fx,1e-3f,N), g_saxpy(fz,fx,1e-3f,N), v_saxpy(fz,fx,1e-3f,N))
  ROW("fadd", N, s_fadd(fz,fx,fy,N), g_fadd(fz,fx,fy,N), v_fadd(fz,fx,fy,N))
  ROW("dscale", (N/2), s_dscale(dy,dx,1.5,N/2), g_dscale(dy,dx,1.5,N/2), v_dscale(dy,dx,1.5,N/2))
  ROW("iadd", N, s_iadd(iz,ix,iy,N), g_iadd(iz,ix,iy,N), v_iadd(iz,ix,iy,N))
  ROW("isum", N, sink += s_isum(ix,N), sink += g_isum(ix,N), sink += v_isum(ix,N))
  ROW("idot", N, sink += s_idot(ix,iy,N), sink += g_idot(ix,iy,N), sink += v_idot(ix,iy,N))
  ROW("imax", N, sink += s_imax(ix,N), sink += g_imax(ix,N), sink += v_imax(ix,N))
  ROW("u8avg", N, s_u8avg(bz,bx,by,N), g_u8avg(bz,bx,by,N), v_u8avg(bz,bx,by,N))
  ROW("u8sum", N, sink += s_u8sum(bx,N), sink += g_u8sum(bx,N), sink += v_u8sum(bx,N))
  ROW("u8xor", N, s_u8xor(bz,bx,N), g_u8xor(bz,bx,N), v_u8xor(bz,bx,N))
  ROW("i2f", N, s_i2f(fz,ix,N), g_i2f(fz,ix,N), v_i2f(fz,ix,N))
  ROW("blend", N, s_blend(bz,bx,by,77,N), g_blend(bz,bx,by,77,N), v_blend(bz,bx,by,77,N))
  ROW("s16gain", N, s_s16gain(sz,sx,20000,N), g_s16gain(sz,sx,20000,N), v_s16gain(sz,sx,20000,N))
  ROW("u8max", N, sink += s_u8max(bx,N), sink += g_u8max(bx,N), sink += v_u8max(bx,N))
  ROW("countc", N, sink += s_countc((char*)bx,N,7), sink += g_countc((char*)bx,N,7), sink += v_countc((char*)bx,N,7))
  ROW("thresh", N, s_thresh(bz,bx,99,N), g_thresh(bz,bx,99,N), v_thresh(bz,bx,99,N))
  ROW("relu", N, s_relu(fz,fx,N), g_relu(fz,fx,N), v_relu(fz,fx,N))
  ROW("sumpos", N, sink += s_sumpos(ix,N), sink += g_sumpos(ix,N), sink += v_sumpos(ix,N))
  ROW("mm64", (64*64*64), s_mm(fz,fx,fy,64), g_mm(fz,fx,fy,64), v_mm(fz,fx,fy,64))
  ROW("ijk64", (64*64*64), s_ijk(fz,fx,fy,64), g_ijk(fz,fx,fy,64), v_ijk(fz,fx,fy,64))
  ROW("fir16", (4080*16), s_fir(fz,fx,fy,4080), g_fir(fz,fx,fy,4080), v_fir(fz,fx,fy,4080))
  ROW("gray", 1365, s_gray(bz,bx,1365), g_gray(bz,bx,1365), v_gray(bz,bx,1365))
  ROW("bgr", 1365, s_bgr(bz,bx,1365), g_bgr(bz,bx,1365), v_bgr(bz,bx,1365))
  ROW("v2add", 2048, s_v2add(fz,fx,1e-3f,2048), g_v2add(fz,fx,1e-3f,2048), v_v2add(fz,fx,1e-3f,2048))
  ROW("fdot", N, sink += s_fdot(fx,fy,N), sink += g_fdot(fx,fy,N), sink += v_fdot(fx,fy,N))
}
