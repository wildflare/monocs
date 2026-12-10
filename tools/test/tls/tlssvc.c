// サービスは _Thread_local の変数を使えない（つなぐときの誤り。tools/test/tls/run.sh）
_Thread_local int sv = 1;
int service_poll(void) { return sv++ < 0; }
