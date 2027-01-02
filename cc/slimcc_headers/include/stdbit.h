// C23 の <stdbit.h>: ビットを数える・調べる関数。型ごとの関数（_uc・_us・_ui・_ul・_ull）と、型で選ぶマクロ。
// 符号付きの型と bool は、規格どおりコンパイルの誤りになる（_BitInt の型も、今は受け付けない）
#ifndef __STDC_VERSION_STDBIT_H__
#define __STDC_VERSION_STDBIT_H__ 202311L

#define __STDC_ENDIAN_LITTLE__ __ORDER_LITTLE_ENDIAN__
#define __STDC_ENDIAN_BIG__    __ORDER_BIG_ENDIAN__
#define __STDC_ENDIAN_NATIVE__ __BYTE_ORDER__

static inline unsigned int __stdbit_count(unsigned long long __v)
{
  __v -= (__v >> 1) & 0x5555555555555555ULL;
  __v = (__v & 0x3333333333333333ULL) + ((__v >> 2) & 0x3333333333333333ULL);
  return (((__v + (__v >> 4)) & 0x0f0f0f0f0f0f0f0fULL) * 0x0101010101010101ULL) >> 56;
}

// slimcc の __builtin_clzll・ctzll は、0 なら 64
#define __STDBIT_FNS(__s, __t) \
  static inline unsigned int stdc_leading_zeros_##__s(__t __x) \
  { return __builtin_clzll(__x) - (64 - 8 * (int)sizeof(__t)); } \
  static inline unsigned int stdc_leading_ones_##__s(__t __x) { return stdc_leading_zeros_##__s((__t)~__x); } \
  static inline unsigned int stdc_trailing_zeros_##__s(__t __x) \
  { return __x ? __builtin_ctzll(__x) : 8 * (int)sizeof(__t); } \
  static inline unsigned int stdc_trailing_ones_##__s(__t __x) { return stdc_trailing_zeros_##__s((__t)~__x); } \
  static inline unsigned int stdc_first_leading_one_##__s(__t __x) \
  { return __x ? stdc_leading_zeros_##__s(__x) + 1 : 0; } \
  static inline unsigned int stdc_first_leading_zero_##__s(__t __x) { return stdc_first_leading_one_##__s((__t)~__x); } \
  static inline unsigned int stdc_first_trailing_one_##__s(__t __x) { return __x ? __builtin_ctzll(__x) + 1 : 0; } \
  static inline unsigned int stdc_first_trailing_zero_##__s(__t __x) { return stdc_first_trailing_one_##__s((__t)~__x); } \
  static inline unsigned int stdc_count_ones_##__s(__t __x) { return __stdbit_count(__x); } \
  static inline unsigned int stdc_count_zeros_##__s(__t __x) { return __stdbit_count((__t)~__x); } \
  static inline _Bool stdc_has_single_bit_##__s(__t __x) { return __x && !(__x & (__t)(__x - 1)); } \
  static inline unsigned int stdc_bit_width_##__s(__t __x) { return 64 - __builtin_clzll(__x); } \
  static inline __t stdc_bit_floor_##__s(__t __x) { return __x ? (__t)(1ULL << (63 - __builtin_clzll(__x))) : 0; } \
  static inline __t stdc_bit_ceil_##__s(__t __x)      /* 入らない大きさなら 0 */ \
  { return __x <= 1 ? 1 : (__t)((1ULL << (63 - __builtin_clzll(__x - 1))) << 1); }
__STDBIT_FNS(uc, unsigned char)
__STDBIT_FNS(us, unsigned short)
__STDBIT_FNS(ui, unsigned int)
__STDBIT_FNS(ul, unsigned long)
__STDBIT_FNS(ull, unsigned long long)
#undef __STDBIT_FNS

#define __STDBIT_SEL(__f, __x) _Generic((__x), unsigned char: __f##_uc, unsigned short: __f##_us, \
  unsigned int: __f##_ui, unsigned long: __f##_ul, unsigned long long: __f##_ull)(__x)
#define stdc_leading_zeros(__x) __STDBIT_SEL(stdc_leading_zeros, __x)
#define stdc_leading_ones(__x) __STDBIT_SEL(stdc_leading_ones, __x)
#define stdc_trailing_zeros(__x) __STDBIT_SEL(stdc_trailing_zeros, __x)
#define stdc_trailing_ones(__x) __STDBIT_SEL(stdc_trailing_ones, __x)
#define stdc_first_leading_zero(__x) __STDBIT_SEL(stdc_first_leading_zero, __x)
#define stdc_first_leading_one(__x) __STDBIT_SEL(stdc_first_leading_one, __x)
#define stdc_first_trailing_zero(__x) __STDBIT_SEL(stdc_first_trailing_zero, __x)
#define stdc_first_trailing_one(__x) __STDBIT_SEL(stdc_first_trailing_one, __x)
#define stdc_count_zeros(__x) __STDBIT_SEL(stdc_count_zeros, __x)
#define stdc_count_ones(__x) __STDBIT_SEL(stdc_count_ones, __x)
#define stdc_has_single_bit(__x) __STDBIT_SEL(stdc_has_single_bit, __x)
#define stdc_bit_width(__x) __STDBIT_SEL(stdc_bit_width, __x)
#define stdc_bit_floor(__x) __STDBIT_SEL(stdc_bit_floor, __x)
#define stdc_bit_ceil(__x) __STDBIT_SEL(stdc_bit_ceil, __x)

#endif
