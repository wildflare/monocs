// 構文解析: ラベルと goto

#include "parse_int.h"

void push_goto(Node *node) {
  for (Scope *sc = scope; sc; sc = sc->parent) {
    if (find_local_label(sc, node->tok)) {
      node->lbl.next = sc->gotos;
      sc->gotos = node;
      return;
    }
  }
  node->lbl.next = fnctx->gotos;
  fnctx->gotos = node;

  node->dfr_from = fnctx->defr;
}

static void set_goto(Node *node, Node *dest) {
  node->jmp.target = dest;

  switch (node->kind) {
  case ND_ASM_GOTO:
    if (node->dfr_from != dest->dfr_from)
      error_tok(node->tok, "asm goto with defer not supported");
  case ND_LABEL_VAL: {
    return;
  }
  }

  if (!dest->dfr_from)
    return;

  DeferStmt *dfr = node->dfr_from;
  for (; dfr; dfr = dfr->next)
    if (dfr == dest->dfr_from)
      break;
  if (!dfr)
    error_tok(node->tok->next, "illegal jump");

  node->dfr_dest = dfr;
  return;
}

void resolve_gotos(Node *fn_body) {
  Node *search_list = fnctx->labels;
  Node live_head = {0};
  Node *live_cur = &live_head;
  HashMap label_cache = {0};
  for (Node *x = fnctx->gotos; x; x = x->lbl.next) {
    HashEntry *ent = hashmap_get_or_insert(&label_cache, x->tok->loc, x->tok->len);
    Node *dest = ent->val;
    if (!dest) {
      Node head = {0};
      Node *cur = &head;
      for (Node *lbl = search_list; lbl; lbl = lbl->lbl.next) {
        if (!equal_tok(lbl->tok, x->tok)) {
          cur = cur->lbl.next = lbl;
          continue;
        }
        if (dest)
          error_tok(x->tok, "duplicated label");
        dest = ent->val = lbl;
        live_cur = live_cur->lbl.next = lbl;
      }
      if (!dest)
        error_tok(x->tok, "use of undeclared label");
      cur->lbl.next = NULL;
      search_list = head.lbl.next;
    }

    set_goto(x, dest);
  }
  free(label_cache.buckets);

  live_cur->lbl.next = fn_body->blk.local_labels;
  fn_body->blk.local_labels = live_head.lbl.next;
}

Node *resolve_local_gotos(void) {
  for (Node *x = scope->gotos; x; x = x->lbl.next) {
    LocalLabel *ll = find_local_label(scope, x->tok);
    if (!ll || !ll->label)
      error_tok(x->tok, "use of undeclared local label");

    set_goto(x, ll->label);
  }

  Node head = {0};
  Node *cur = &head;
  for (LocalLabel *ll = scope->labels; ll; ll = ll->next)
    if (ll->label)
      cur = cur->lbl.next = ll->label;
  return head.lbl.next;
}
