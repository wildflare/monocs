// hostname: 機械の名前（GNU の hostname と同じ出力。Monocs では変えられない。2026-11-27）
#define _GNU_SOURCE
#include <stdio.h>
#include <unistd.h>

int main(int argc, char **argv)
{
    if (argc > 1 && argv[1][0] != '-') {
        fprintf(stderr, "hostname: you must be root to change the host name\n");
        return 1;
    }
    char name[256];
    if (gethostname(name, sizeof name) != 0) {
        perror("hostname");
        return 1;
    }
    puts(name);
    return 0;
}
