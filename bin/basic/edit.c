// 行の編集。シェル（/usr/bin/sh）と同じものを、履歴のファイルと待ち方だけ変えて使う。Linux で試すときは空
#if __has_include(<monocs_shell.h>)
#define HISTORY_FILE "/root/.basic_history"
#define LINE_EDIT_WAIT() poll(&(struct pollfd){.fd = 0, .events = POLLIN}, 1, -1)
#define LINE_EDIT_PENDING() pushed_key()      // 端末に聞いている間に打たれたキー（term.c）
int pushed_key(void);
#include "../sh/lineedit.c"
#endif
