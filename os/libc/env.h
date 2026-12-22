// アプリの環境変数（os/libc/env.c）
#pragma once

void env_app_begin(void);   // アプリを始める（posix_app_begin から）
void env_app_end(void);     // アプリが終わった: 始めたときの環境変数に戻す（アプリのヒープを捨てる前に）

// アプリから呼ぶ setenv・unsetenv・putenv（OS API 表）
int app_setenv(const char *name, const char *value, int overwrite);
int app_unsetenv(const char *name);
int app_putenv(char *string);
