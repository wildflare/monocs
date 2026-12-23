// 構文解析: asm

#include "parse_int.h"

static AsmParam *asm_params(Token **rest, Token *tok) {
  AsmParam head = {0};
  AsmParam *cur = &head;

  while (tok->kind != TK_COLON && tok->kind != TK_COLON2 && tok->kind != TK_RPAREN) {
    if (cur != &head)
      tok = skip_tk(tok, TK_COMMA);

    cur = cur->next = arena_calloc(&ast_arena, sizeof(AsmParam));

    if (consume_tk(&tok, tok, TK_LBRACK)) {
      cur->name = tok;
      tok = skip_tk(tok->next, TK_RBRACK);
    }
    cur->constraint = str_tok(&tok, tok);
    cur->arg = expression(&tok, skip_tk(tok, TK_LPAREN));
    add_type(cur->arg);
    tok = skip_tk(tok, TK_RPAREN);
  }
  *rest = tok;
  return head.next;
}

static Token *asm_clobbers(Token **rest, Token *tok) {
  Token *first = NULL;

  while (tok->kind != TK_COLON && tok->kind != TK_COLON2 && tok->kind != TK_RPAREN) {
    if (!first) {
      first = str_tok(&tok, tok);
      continue;
    }
    tok = skip_tk(tok, TK_COMMA);
    str_tok(&tok, tok);
  }
  *rest = tok;
  return first;
}

static AsmParam *asm_labels(Token **rest, Token *tok) {
  AsmParam head = {0};
  AsmParam *cur = &head;

  while (tok->kind != TK_RPAREN) {
    if (cur != &head)
      tok = skip_tk(tok, TK_COMMA);

    Node *node = new_node(ND_ASM_GOTO, ident_tok(&tok, tok));
    push_goto(node);

    cur = cur->next = arena_calloc(&ast_arena, sizeof(AsmParam));
    cur->arg = node;
  }
  *rest = tok;
  return head.next;
}

Node *asm_stmt(Token **rest, Token *tok) {
  Node *node = new_node(ND_ASM, tok);
  Token *start = tok;
  tok = tok->next;
  bool is_asm_goto = false;

  for (;; tok = tok->next) {
    if (tok->kind == TK_inline || tok->kind == TK_volatile)
      continue;

    if (tok->kind == TK_goto) {
      is_asm_goto = true;
      continue;
    }
    break;
  }
  node->gasm.str_tok = str_tok(&tok, skip_tk(tok, TK_LPAREN));

  for (int colons = 0;;) {
    if (tok->kind == TK_COLON)
      colons += 1;
    else if (tok->kind == TK_COLON2)
      colons += 2;
    else
      break;

    switch (colons) {
    case 1: node->gasm.outputs = asm_params(&tok, tok->next); continue;
    case 2: node->gasm.inputs = asm_params(&tok, tok->next); continue;
    case 3: node->gasm.clobbers = asm_clobbers(&tok, tok->next); continue;
    case 4:
      if (is_asm_goto) {
        node->gasm.labels = asm_labels(&tok, tok->next);
        continue;
      }
    }
    break;
  }
  *rest = skip_tk(tok, TK_RPAREN);
  // 本文・制約・clobber の字句は、この関数をほかの関数に展開するときにも読む（ir_asm_inlinable）ので残す
  for (Token *t = start; t && t != *rest; t = t->next)
    t->is_live = true;
  node->gasm.str_tok->is_live = true;
  return node;
}
