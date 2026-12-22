// host 名前...: 名前から IP アドレスを引く（DNS。IPv4 と IPv6）。Monocs に付いてくるアプリ（/bin）。出力は Linux の host と同じ形
#include <arpa/inet.h>
#include <netdb.h>
#include <stdio.h>

int main(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr, "Usage: host NAME...\n");
        return 1;
    }
    int status = 0;
    for (int i = 1; i < argc; i++) {
        struct addrinfo hints = {.ai_socktype = SOCK_STREAM}, *res;
        if (getaddrinfo(argv[i], nullptr, &hints, &res) != 0) {
            printf("Host %s not found\n", argv[i]);
            status = 1;
            continue;
        }
        for (int family = AF_INET;; family = AF_INET6) {    // Linux の host と同じく IPv4 が先
            for (struct addrinfo *p = res; p; p = p->ai_next) {
                char ip[NI_MAXHOST];
                if (p->ai_family == family &&
                    getnameinfo(p->ai_addr, p->ai_addrlen, ip, sizeof ip, nullptr, 0, NI_NUMERICHOST) == 0)
                    printf("%s has %s %s\n", argv[i], family == AF_INET ? "address" : "IPv6 address", ip);
            }
            if (family == AF_INET6)
                break;
        }
        freeaddrinfo(res);
    }
    return status;
}
