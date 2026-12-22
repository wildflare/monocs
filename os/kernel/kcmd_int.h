// カーネルのコマンドの中だけの宣言: kcmd.c・kcmd_run.c・kcmd_boot.c・kcmd_sys.c・kcmd_app.c
// ほかの部分は kcmd.h を読む

#pragma once

#define LINE_MAX_LEN    1024
// ---- kcmd.c ----
void kcmd_report_errno(const char *what);

// ---- kcmd_run.c ----
int cmd_run(int argc, char **argv);
int cmd_cache(int argc, char **argv);

// ---- kcmd_boot.c ----
int cmd_recv(int argc, char **argv);
int cmd_reboot(int argc, char **argv);
int cmd_tryboot(int argc, char **argv);
int cmd_poweroff(int, char **);
int cmd_watchdog(int argc, char **argv);

// ---- kcmd_sys.c ----
int cmd_mem(int argc, char **argv);
int cmd_usb(int, char **);
int cmd_svc(int argc, char **argv);
int cmd_sync(int, char **);
int cmd_date(int argc, char **argv);
int cmd_uptime(int, char **);
int cmd_dmesg(int argc, char **argv);
