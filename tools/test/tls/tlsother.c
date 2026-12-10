// tlstest.c と一緒に作る: 別のファイルの _Thread_local 変数（initial-exec の参照）
_Thread_local int tother = 5;
int other_get(void) { return tother; }
void other_add(int n) { tother += n; }
int *other_addr(void) { return &tother; }
