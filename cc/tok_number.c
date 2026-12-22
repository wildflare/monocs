// 字句解析: 数の定数

#include "tok_int.h"

// The definition of the numeric literal at the preprocessing stage
// is more relaxed than the definition of that at the later stages.
// In order to handle that, a numeric literal is tokenized as a
// "pp-number" token first and then converted to a regular number
// token after preprocessing.
Token *new_pp_number(const char *start, const char *p) {
  for (;;) {
    if (Is_c_ident(*p) || *p == '.') {
      p++;
      continue;
    }
    if ((*p == '+' || *p == '-') && (Casecmp(p[-1], 'e') || Casecmp(p[-1], 'p'))) {
      p++;
      continue;
    }
    if (*p == '\'' && Isalnum(p[1]) && opt_std >= STD_C23) {
      p += 2;
      continue;
    }
    if ((unsigned char)*p >= 128) {
      if (is_ident2(decode_utf8(&p, p)))
        continue;
    }
    break;
  }
  return new_token(TK_PP_NUM, start, p);
}

static void push_digit(BitBuf **_data, size_t *_cnt32, int base, int digit) {
  size_t cnt32 = *_cnt32;
  BitBuf *data = *_data;

  uint64_t accum = digit;
  for (size_t i = 0; i < cnt32; i++) {
    accum += (uint64_t)base * (&data->as32)[i];
    (&data->as32)[i] = (uint32_t)accum;
    accum >>= 32;
  }
  if (accum) {
    if ((cnt32 & 1) == 0)
      data = realloc(data, (cnt32 / 2 + 1) * sizeof(BitBuf));
    (&data->as32)[cnt32++] = (uint32_t)accum;
  }
  *_data = data;
  *_cnt32 = cnt32;
}

static bool convert_pp_bitint(const char *begin, const char *end, Node *node, int base,
                              bool is_unsigned) {
  BitBuf *data = calloc(1, sizeof(BitBuf));
  size_t cnt32 = 1;

  for (const char *p = begin; p != end; p++) {
    int digit;
    if (*p >= 'a')
      digit = *p - 'a' + 10;
    else if (*p >= 'A')
      digit = *p - 'A' + 10;
    else
      digit = *p - '0';

    if (digit >= base)
      return false;

    push_digit(&data, &cnt32, base, digit);
  }

  int64_t bit_width = 0;
  uint32_t top_limb = (&data->as32)[cnt32 - 1];
  if (top_limb) {
#ifndef Clz64
    for (int i = 0; i < 32; i++)
      if (top_limb & (1ULL << i))
        bit_width = i + 1;
#else
    bit_width = 64 - Clz64(top_limb);
#endif
    bit_width += (cnt32 - 1) * 32 + !is_unsigned;
  } else {
    bit_width = (is_unsigned || opt_std > STD_C23) ? 1 : 2;
  }

  size_t cnt64 = (bit_width + 63) / 64;
  if (cnt64 * 2 > cnt32) {
    data = realloc(data, cnt64 * sizeof(uint64_t));
    (&data->as32)[cnt32] = 0;
  }

  node->num.bitint_data = data;
  node->ty = new_bitint(bit_width, node->tok);
  node->ty->is_unsigned = is_unsigned;
  return true;
}

static bool convert_pp_int(const char *loc, int len, Node *node) {
  const char *p = loc;
  const char *p_end = loc + len;

  // Read a binary, octal, decimal or hexadecimal number.
  int base = 10;
  if (*p == '0') {
    if (Casecmp(p[1], 'x') && Isxdigit(p[2])) {
      p += 2;
      base = 16;
    } else if (Casecmp(p[1], 'b') && (p[2] == '0' || p[2] == '1')) {
      p += 2;
      base = 2;
    } else {
      if (Casecmp(p[1], 'o') && Inrange(p[2], '0', '7'))
        p += 2;
      base = 8;
    }
  }

  const char *digit_begin = p;
  uint64_t val = strtoull(p, (char **)&p, base);
  const char *digit_end = p;

  bool u = false;
  bool ll = false;
  bool l = false;
  bool wb = false;

  if (Casecmp(*p, 'u'))
    u = true, p++;

  if (Casecmp(*p, 'l')) {
    if (*p == p[1])
      ll = true, p += 2;
    else
      l = true, p += 1;
  } else if (Startswith2(p, 'w', 'b') || Startswith2(p, 'W', 'B')) {
    wb = true, p += 2;
  }

  if (!u && Casecmp(*p, 'u'))
    u = true, p++;

  if (p != p_end)
    return false;
  if (!node)
    return true;
  if (wb)
    return convert_pp_bitint(digit_begin, digit_end, node, base, u);

  Type *ty;
  Type *max_ty = (base == 10) ? ty_ullong : ty_ulong;
  if (ll && u)
    ty = ty_ullong;
  else if (l && u)
    ty = ty_ulong;
  else if (u)
    ty = (val > UINT32_MAX) ? ty_ulong : ty_uint;
  else if (ll)
    ty = (val > INT64_MAX) ? ty_ullong : ty_llong;
  else if (l)
    ty = (val > INT64_MAX) ? max_ty : ty_long;
  else if (val > INT64_MAX)
    ty = max_ty;
  else if (val > UINT32_MAX)
    ty = ty_long;
  else if (val > INT32_MAX)
    ty = (base == 10) ? ty_long : ty_uint;
  else
    ty = ty_int;

  node->num.val = val;
  node->ty = ty;
  return true;
}

static const char *filter_digit_sep(Token *tok, int *len) {
  if (opt_std < STD_C23) {
    *len = tok->len;
    return tok->loc;
  }

  size_t buflen = digit_sep_buflen;
  char *buf = digit_sep_buf;

  if (tok->len >= buflen) {
    buflen = tok->len + 1;
    buf = realloc(buf, buflen);
    digit_sep_buf = buf;
    digit_sep_buflen = buflen;
  }
  int cnt = 0;
  for (int i = 0; i < tok->len; i++) {
    if (tok->loc[i] == '\'')
      continue;
    buf[cnt++] = tok->loc[i];
  }
  buf[cnt] = '\0';
  *len = cnt;
  return buf;
}

bool is_pp_token_int(Token *tok) {
  int len;
  const char *p = filter_digit_sep(tok, &len);

  return convert_pp_int(p, len, NULL);
}

TLS bool convert_pp_imag_ok, convert_pp_imag;

// 数の字句が虚数の定数（1.0i など）か（16 進の数には i・j がない。p の指数の後ろでも同じ）
bool is_pp_number_imag(Token *tok) {
  if (tok->kind != TK_PP_NUM && tok->kind != TK_PP_NUM_PPEV)
    return false;
  for (int i = 0; i < tok->len; i++) {
    char c = tok->loc[i];
    if (c == 'i' || c == 'I' || c == 'j' || c == 'J')
      return true;
  }
  return false;
}

void convert_pp_number(Token *tok, Node *node) {
  convert_pp_imag = false;
  if (tok->kind == TK_CHAR_LIT) {
    if ((uint64_t)tok->ival >> tok->ty->size * 8)
      error_tok(tok, "character too large for literal type");
    node->num.val = eval_sign_extend(tok->ty, tok->ival);
    node->ty = tok->ty;
    return;
  }

  int len;
  const char *p = filter_digit_sep(tok, &len);

  if (convert_pp_int(p, len, node))
    return;

  // If it's not an integer, it must be a floating point constant.
  char *end;
  long_double_t val = strtod(p, &end);
  Type *ty;
  // 虚数の定数（GNU の拡張）: i・I・j・J が f・l の前か後に 1 つ（convert_pp_imag_ok のときだけ）
  if (*end == 'i' || *end == 'I' || *end == 'j' || *end == 'J') {
    convert_pp_imag = true;
    end++;
  }
  if (*end == 'f' || *end == 'F') {
    val = strtof(p, NULL);
    ty = ty_float;
    end++;
  } else if (*end == 'l' || *end == 'L') {
#ifndef BOOTSTRAP_NO_LDOUBLE
    val = strtold(p, NULL);
#endif
    ty = ty_ldouble;
    end++;
  } else {
    ty = ty_double;
  }

  if (!convert_pp_imag && (*end == 'i' || *end == 'I' || *end == 'j' || *end == 'J')) {
    convert_pp_imag = true;
    end++;
  }
  if (&p[len] != end)
    error_tok(tok, "invalid numeric constant");
  if (convert_pp_imag && !convert_pp_imag_ok)
    error_tok(tok, "imaginary constants are not supported here");

  node->num.fval = val;
  node->ty = ty;
}
