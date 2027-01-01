// 字句解析: 誤りの表示、字句の確かめ

#include "tok_int.h"

TLS File *current_file;

// True if the current position is at the beginning of a line
TLS bool at_bol;

// True if the current position follows a space character
TLS bool has_space;

// Reports an error and exit.
void error(const char *fmt, ...) {
  gen_par_check();
  va_list ap;
  va_start(ap, fmt);
  vfprintf(stderr, fmt, ap);
  va_end(ap);
  fprintf(stderr, "\n");
  cleanup_exit(1);
}

void error_ice(const char *file, int32_t line) {
  error("internal error at %s:%" PRIi32, file, line);
}

// 診断の表示は GCC と同じ形（2026-12-03。ユーザーと合意）:
//   FILE:LINE:COL: error: MESSAGE
//       5 |     int x = 3
//         |              ^~~
//         |              ;          （直し方の案があるとき）
// COL は表示の幅で数えた 1 からの桁。下線はトークンの長さ（同じ行の中）。
static TLS const char *diag_fixit;  // 次に出す診断に付ける「ここにこれを足す」（error_expected）・「これに替える」（error_tok_replace）
static TLS int diag_fixit_len;      // 替える文字の数（0 なら足す）
static TLS const char *diag_trailer;    // 次に出す診断の後に付ける行（note: … など。error_tok_trailer）

// 行の頭から loc までと同じ幅の空白（タブはタブのまま。表示の行とずれないように）
static void put_pad(const char *line, const char *loc) {
  const char *seg = line;
  for (const char *p = line; p < loc; p++) {
    if (*p == '\t') {
      fprintf(stderr, "%*s\t", display_width(seg, p - seg), "");
      seg = p + 1;
    }
  }
  fprintf(stderr, "%*s", display_width(seg, loc - seg), "");
}

// -fdiagnostics-parseable-fixits（GCC と同じ形。列は 1 からのバイト）: FILE の [L:C, L:C + len) を text に替える。
// bin/cfix が読む
static void put_fixit(const char *filename, int line, int col, int len, const char *text) {
  fprintf(stderr, "fix-it:\"%s\":{%d:%d-%d:%d}:\"", filename, line, col, line, col + len);
  for (const char *p = text; *p; p++) {
    if (*p == '\n')
      fputs("\\n", stderr);
    else if (*p == '"' || *p == '\\')
      fprintf(stderr, "\\%c", *p);
    else
      fputc(*p, stderr);
  }
  fputs("\"\n", stderr);
}

static void verror_at(const char *sev, const char *filename, const char *input, int line_no,
                      const char *loc, int len, const char *fmt, va_list ap) {
  gen_par_check();
  // Find a line containing `loc`.
  const char *line = loc;
  while (input < line && line[-1] != '\n')
    line--;

  const char *end = loc;
  while (*end && *end != '\n')
    end++;

  int col = display_width(line, loc - line) + 1;
  fprintf(stderr, "%s:%d:%d: %s: ", filename, line_no, col, sev);
  vfprintf(stderr, fmt, ap);
  fprintf(stderr, "\n");

  // 行と、印
  fprintf(stderr, "%5d | %.*s\n", line_no, (int)(end - line), line);
  fprintf(stderr, "      | ");
  put_pad(line, loc);
  fprintf(stderr, "^");
  if (len > end - loc)
    len = end - loc;
  for (int w = display_width(loc, len > 0 ? len : 0); w > 1; w--)
    fprintf(stderr, "~");
  fprintf(stderr, "\n");
  if (diag_fixit) {
    fprintf(stderr, "      | ");
    put_pad(line, loc);
    fprintf(stderr, "%s\n", diag_fixit);
    if (opt_fixits)
      put_fixit(filename, line_no, (int)(loc - line) + 1, diag_fixit_len, diag_fixit);
    diag_fixit = NULL;
    diag_fixit_len = 0;
  }
  if (diag_trailer) {
    fprintf(stderr, "%s\n", diag_trailer);
    diag_trailer = NULL;
  }
}

static void print_display_file(Token *tok, Token *tok2) {
  if (tok->display_line_no)
    if (tok2->file->file_no != tok->display_file_no || tok2->line_no != tok->display_line_no)
      fprintf(stderr, "%s:%d | ", display_files.data[tok->display_file_no],
              tok->display_line_no);
}

static void vdiag_tok(Token *tok, const char *sev, const char *fmt, va_list ap) {
  gen_par_check();
  if (tok->file->is_placeholder) {
    verror_at(sev, tok->file->name, tok->loc, 1, tok->loc, tok->len, fmt, ap);
  } else {
    if (!tok->origin)
      print_display_file(tok, tok);
    verror_at(sev, tok->file->name, tok->file->contents, tok->line_no, tok->loc, tok->len, fmt, ap);
  }

  if (tok->origin) {
    print_display_file(tok, tok->origin);
    notice_tok(tok->origin, "in expansion of macro");
  }
}

void verror_at_tok(Token *tok, const char *fmt, va_list ap) {
  vdiag_tok(tok, "error", fmt, ap);
}

void error_at(const char *loc, const char *fmt, ...) {
  int line_no = 1;
  for (const char *p = current_file->contents; p < loc; p++)
    if (*p == '\n')
      line_no++;

  va_list ap;
  va_start(ap, fmt);
  verror_at("error", current_file->name, current_file->contents, line_no, loc, 1, fmt, ap);
  va_end(ap);
  cleanup_exit(1);
}

void error_tok(Token *tok, const char *fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  vdiag_tok(tok, "error", fmt, ap);
  va_end(ap);
  cleanup_exit(1);
}

// 名前 tok の打ちまちがい: 「did you mean」の文と、name（長さ len）に替える案を付けて止まる（2027-01-01）
void error_tok_replace(Token *tok, const char *name, int len, const char *fmt, ...) {
  static TLS char text[128];
  if (!tok->origin && !tok->file->is_placeholder && len < (int)sizeof text) {
    memcpy(text, name, len);
    text[len] = '\0';
    diag_fixit = text;
    diag_fixit_len = tok->len;
  }
  va_list ap;
  va_start(ap, fmt);
  vdiag_tok(tok, "error", fmt, ap);
  va_end(ap);
  cleanup_exit(1);
}

// 足りない #include <header> の誤り。足す所は、#if の中でない最後の #include の次の行（なければファイルの頭）
void error_tok_include(Token *tok, const char *header, const char *fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  vdiag_tok(tok, "error", fmt, ap);
  va_end(ap);
  if (opt_fixits && !tok->origin && !tok->file->is_placeholder) {
    int at = 1, depth = 0, line = 1;
    for (const char *p = tok->file->contents; p < tok->loc; line++) {
      const char *q = p + strspn(p, " \t");
      if (*q == '#') {
        q += 1 + strspn(q + 1, " \t");
        if (!strncmp(q, "if", 2))
          depth++;
        else if (!strncmp(q, "endif", 5))
          depth--;
        else if (!strncmp(q, "include", 7) && !depth)
          at = line + 1;
      }
      p += strcspn(p, "\n");
      if (!*p)
        break;
      p++;
    }
    char text[96];
    snprintf(text, sizeof text, "#include <%s>\n", header);
    put_fixit(tok->file->name, at, 1, 0, text);
  }
  cleanup_exit(1);
}

// 印の行の後に trailer（note: … など）を付けて止まる
void error_tok_trailer(Token *tok, const char *trailer, const char *fmt, ...) {
  diag_trailer = trailer;
  va_list ap;
  va_start(ap, fmt);
  vdiag_tok(tok, "error", fmt, ap);
  va_end(ap);
  cleanup_exit(1);
}

void warn_tok(Token *tok, const char *fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  vdiag_tok(tok, opt_werror ? "error" : "warning", fmt, ap);
  va_end(ap);
  if (opt_werror)
    cleanup_exit(1);
}

void notice_tok(Token *tok, const char *fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  vdiag_tok(tok, "note", fmt, ap);
  va_end(ap);
}

static void diag_at(const char *input, const char *filename, int line_no, const char *loc,
                    const char *fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  verror_at("error", filename, input, line_no, loc, 1, fmt, ap);
  va_end(ap);
}

// [line, p) の中の // の注釈の始め（文字列・文字の定数・/* */ の中は除く）。なければ NULL
static const char *line_comment_in(const char *line, const char *p) {
  for (const char *q = line; q < p; q++) {
    if (*q == '"' || *q == '\'') {
      char quote = *q;
      for (q++; q < p && *q != quote; q++)
        if (*q == '\\' && q + 1 < p)
          q++;
    } else if (q + 1 < p && q[0] == '/' && q[1] == '*') {
      for (q += 2; q + 1 < p && !(q[0] == '*' && q[1] == '/'); q++)
        ;
      q++;
    } else if (q + 1 < p && q[0] == '/' && q[1] == '/') {
      return q;
    }
  }
  return NULL;
}

// loc より前の、空白と注釈でない最後の文字の次。前のコードが前処理の行（#…）にあるとき・見つからないときは NULL
static const char *prev_code_end(const char *input, const char *loc) {
  const char *p = loc;
  for (;;) {
    while (p > input && (p[-1] == ' ' || p[-1] == '\t' || p[-1] == '\r' || p[-1] == '\n' ||
                         p[-1] == '\f' || p[-1] == '\v'))
      p--;
    if (p == input)
      return NULL;
    if (p - input >= 2 && p[-2] == '*' && p[-1] == '/') {   // /* … */ の終わり: 始めまで戻る
      const char *q = p - 2;
      while (q - input >= 2 && !(q[-2] == '/' && q[-1] == '*'))
        q--;
      if (q - input < 2)
        return NULL;
      p = q - 2;
      continue;
    }
    const char *line = p;
    while (line > input && line[-1] != '\n')
      line--;
    const char *c = line_comment_in(line, p);
    if (c) {
      p = c;
      continue;
    }
    while (line < p && (*line == ' ' || *line == '\t'))
      line++;
    if (*line == '#')
      return NULL;
    return p;
  }
}

// 「what が来るはず」の誤り（2026-12-03）。tok が行の頭（か、ファイルの終わり）で fixit があれば、足りないのは
// 前の行の終わりなので、そこを指して「ここに fixit を足す」と出す（GCC と同じ。「;」を忘れると、前は次の行の頭を
// 指していた）
// 同じ行の中でも、閉じる字句の前なら足りないのはその手前（「return v * 2 }」の ;、「f(a;」の )。2027-01-01。ほかの字句の
// 前では、別のまちがいかもしれないので、字句そのものを指すだけ）
static bool missing_before(Token *tok, const char *fixit) {
  if (!fixit)
    return false;
  if (tok->at_bol)
    return true;
  return *fixit == ';' ? equal(tok, "}") : (*fixit == ')' || *fixit == ']') && (equal(tok, ";") || equal(tok, "{"));
}

void error_expected(Token *tok, const char *what, const char *fixit) {
  bool eof = tok->kind == TK_EOF;
  if ((missing_before(tok, fixit) || eof) && !tok->origin && !tok->file->is_placeholder) {
    const char *input = tok->file->contents;
    const char *p = prev_code_end(input, tok->loc);
    if (p) {
      int line_no = tok->line_no;
      for (const char *q = p; q < tok->loc; q++)
        if (*q == '\n')
          line_no--;
      // ファイルの終わりの字句の行番号は、最後の行の次のことがある。p の行は数え直す
      if (eof) {
        line_no = 1;
        for (const char *q = input; q < p; q++)
          if (*q == '\n')
            line_no++;
      }
      diag_fixit = fixit;
      if (eof)
        diag_at(input, tok->file->name, line_no, p, "expected %s at end of input", what);
      else
        diag_at(input, tok->file->name, line_no, p, "expected %s before '%.*s'", what,
                tok->len > 24 ? 24 : tok->len, tok->loc);
      cleanup_exit(1);
    }
  }
  if (eof)
    error_tok(tok, "expected %s at end of input", what);
  error_tok(tok, "expected %s before '%.*s'", what, tok->len > 24 ? 24 : tok->len, tok->loc);
}

bool equal_rest(Token *tok, const char *op) {
  return strlen(op) == tok->len && !memcmp(tok->loc, op, tok->len);
}

// op か __op__（snprintf で作らずに比べる。2026-11-16）
bool equal_ext(Token *tok, const char *op) {
  if (equal(tok, op))
    return true;
  size_t n = strlen(op);
  return tok->len == n + 4 && !memcmp(tok->loc, "__", 2) && !memcmp(tok->loc + 2, op, n) &&
         !memcmp(tok->loc + 2 + n, "__", 2);
}

bool consume(Token **rest, Token *tok, const char *str) {
  if (equal(tok, str)) {
    *rest = tok->next;
    return true;
  }
  return false;
}

bool consume_tk(Token **rest, Token *tok, TokenKind kind) {
  if (tok->kind == kind) {
    *rest = tok->next;
    return true;
  }
  return false;
}

Token *skip_tk(Token *tok, TokenKind kind) {
  if (tok->kind == kind)
    return tok->next;

  static const char *const tbl[] = {
    // clang-format off
    [TK_LPAREN] = "(",
    [TK_RPAREN] = ")",
    [TK_COMMA] = ",",
    [TK_SEMI] = ";",
    [TK_COLON] = ":",
    [TK_DOT3] = "...",
    [TK_EQ] = "=",
    [TK_LCURLY] = "{",
    [TK_RCURLY] = "}",
    [TK_LBRACK] = "[",
    [TK_RBRACK] = "]",
    [TK_while] = "while",
    // clang-format on
  };

  if (kind < sizeof(tbl) / sizeof(*tbl)) {
    const char *str = tbl[kind];
    if (str) {
      char what[16];
      snprintf(what, sizeof what, "'%s'", str);
      bool closer = kind == TK_SEMI || kind == TK_RPAREN || kind == TK_RBRACK || kind == TK_RCURLY;
      error_expected(tok, what, closer ? str : NULL);
    }
  }
  error_tok(tok, "expected 'TokenKind %d'", kind);
}
