// uname（Linux（glibc 2.41）と同じ形。picolibc にはない。2026-11-27。本体は os/libc/posix.c）
#ifndef _SYS_UTSNAME_H
#define _SYS_UTSNAME_H 1

#ifdef __cplusplus
extern "C" {
#endif

#define _UTSNAME_LENGTH 65

struct utsname {
    char sysname[_UTSNAME_LENGTH];      // "Monocs"
    char nodename[_UTSNAME_LENGTH];     // gethostname と同じ
    char release[_UTSNAME_LENGTH];
    char version[_UTSNAME_LENGTH];
    char machine[_UTSNAME_LENGTH];      // "aarch64"
    char domainname[_UTSNAME_LENGTH];   // "(none)"
};

int uname(struct utsname *buf);

#ifdef __cplusplus
}
#endif

#endif
