// ベクトル化の候補のループ。n は 4096（L1 に入る大きさ）
#define N 4096
void PRE(saxpy)(float *restrict y, const float *restrict x, float a, int n) { for (int i = 0; i < n; i++) y[i] += a * x[i]; }
void PRE(fadd)(float *z, const float *x, const float *y, int n) { for (int i = 0; i < n; i++) z[i] = x[i] + y[i]; }
void PRE(dscale)(double *y, const double *x, double a, int n) { for (int i = 0; i < n; i++) y[i] = a * x[i]; }
void PRE(iadd)(int *z, const int *x, const int *y, int n) { for (int i = 0; i < n; i++) z[i] = x[i] + y[i]; }
int PRE(isum)(const int *x, int n) { int s = 0; for (int i = 0; i < n; i++) s += x[i]; return s; }
int PRE(idot)(const int *x, const int *y, int n) { int s = 0; for (int i = 0; i < n; i++) s += x[i] * y[i]; return s; }
int PRE(imax)(const int *x, int n) { int m = x[0]; for (int i = 1; i < n; i++) if (x[i] > m) m = x[i]; return m; }
void PRE(u8avg)(unsigned char *z, const unsigned char *x, const unsigned char *y, int n) { for (int i = 0; i < n; i++) z[i] = (x[i] + y[i]) >> 1; }
unsigned PRE(u8sum)(const unsigned char *x, int n) { unsigned s = 0; for (int i = 0; i < n; i++) s += x[i]; return s; }
void PRE(u8xor)(unsigned char *z, const unsigned char *x, int n) { for (int i = 0; i < n; i++) z[i] ^= x[i]; }
void PRE(i2f)(float *z, const int *x, int n) { for (int i = 0; i < n; i++) z[i] = x[i] * 0.5f; }
float PRE(fdot)(const float *x, const float *y, int n) { float s = 0; for (int i = 0; i < n; i++) s += x[i] * y[i]; return s; }
void PRE(blend)(unsigned char *z, const unsigned char *x, const unsigned char *y, int k, int n) { for (int i = 0; i < n; i++) z[i] = (x[i] * k + y[i] * (255 - k)) >> 8; }
void PRE(s16gain)(short *z, const short *x, int k, int n) { for (int i = 0; i < n; i++) z[i] = (x[i] * k) >> 15; }
int PRE(u8max)(const unsigned char *x, int n) { int m = 0; for (int i = 0; i < n; i++) if (x[i] > m) m = x[i]; return m; }
int PRE(countc)(const char *s, int n, char c) { int k = 0; for (int i = 0; i < n; i++) if (s[i] == c) k++; return k; }
void PRE(thresh)(unsigned char *y, const unsigned char *x, int t, int n) { for (int i = 0; i < n; i++) y[i] = x[i] > t ? 255 : 0; }
void PRE(relu)(float *y, const float *x, int n) { for (int i = 0; i < n; i++) y[i] = x[i] < 0 ? 0 : x[i]; }
int PRE(sumpos)(const int *x, int n) { int s = 0; for (int i = 0; i < n; i++) if (x[i] > 0) s += x[i]; return s; }
void PRE(mm)(float *c, const float *a, const float *b, int n) { for (int i = 0; i < n; i++) for (int k = 0; k < n; k++) for (int j = 0; j < n; j++) c[i * n + j] += a[i * n + k] * b[k * n + j]; }
void PRE(gray)(unsigned char *d, const unsigned char *s, int n) { for (int i = 0; i < n; i++) d[i] = (s[i * 3] * 77 + s[i * 3 + 1] * 150 + s[i * 3 + 2] * 29) >> 8; }
void PRE(bgr)(unsigned char *d, const unsigned char *s, int n) { for (int i = 0; i < n * 3; i += 3) { d[i] = s[i + 2]; d[i + 1] = s[i + 1]; d[i + 2] = s[i]; } }
void PRE(v2add)(float *a, const float *b, float k, int n) { for (int i = 0; i < n; i++) { a[2 * i] += b[2 * i] * k; a[2 * i + 1] += b[2 * i + 1] * k; } }
void PRE(ijk)(float *restrict c, const float *a, const float *b, int n) { for (int i = 0; i < n; i++) for (int j = 0; j < n; j++) { float s = 0; for (int k = 0; k < n; k++) s += a[i * n + k] * b[k * n + j]; c[i * n + j] = s; } }
void PRE(fir)(float *restrict d, const float *s, const float *h, int n) { for (int i = 0; i < n; i++) { float t = 0; for (int k = 0; k < 16; k++) t += s[i + k] * h[k]; d[i] = t; } }
