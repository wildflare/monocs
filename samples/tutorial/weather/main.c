// Chapter 10: a small HTTP server for viewing sensor readings in a browser
//   run weather              show BME280 readings at http://(Monocs's address):8080/
//   run weather --demo       without a sensor, with made-up values
//   svc start weather [--demo]  run in the background as a service (on core 3) (chapter 11)
// The page reloads itself every 5 s. /data returns the same values as JSON
#include <arpa/inet.h>
#include <fcntl.h>
#include <math.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>
#include "bme280.h"

#define PORT 8080
#define SENSOR_BUS NULL
#define SENSOR_ADDR 0x76

static int demo;

static int measure(double *t, double *h, double *p)
{
    if (demo) {                                    // make plausible values (changing slowly)
        double s = (double)time(NULL) / 60.0;
        *t = 22.0 + 2.0 * sin(s);
        *h = 45.0 + 5.0 * cos(s / 2);
        *p = 1013.0 + 3.0 * sin(s / 5);
        return 0;
    }
    return bme280_read(t, h, p);
}

static void reply(int c, const char *type, const char *body)
{
    char head[256];
    int n = snprintf(head, sizeof head,
                     "HTTP/1.0 200 OK\r\nContent-Type: %s\r\nContent-Length: %zu\r\nConnection: close\r\n\r\n", type,
                     strlen(body));
    write(c, head, n);
    write(c, body, strlen(body));
}

static void handle(int c)
{
    char req[1024];
    int n = read(c, req, sizeof req - 1);          // look only at the first line of the request ("GET /path HTTP/1.1")
    if (n <= 0)
        return;
    req[n] = 0;
    char path[256] = "/";
    sscanf(req, "GET %255s", path);

    double t, h, p;
    int ok = measure(&t, &h, &p) == 0;
    char body[2048];
    if (strcmp(path, "/data") == 0) {
        if (ok)
            snprintf(body, sizeof body, "{\"temperature\": %.2f, \"humidity\": %.1f, \"pressure\": %.2f}\n", t, h, p);
        else
            snprintf(body, sizeof body, "{\"error\": \"no sensor\"}\n");
        reply(c, "application/json", body);
        return;
    }
    snprintf(body, sizeof body,
             "<!DOCTYPE html><html><head><meta charset=\"utf-8\">"
             "<meta name=\"viewport\" content=\"width=device-width\">"
             "<meta http-equiv=\"refresh\" content=\"5\"><title>Monocs weather</title>"
             "<style>body{font-family:sans-serif;margin:2em} .v{font-size:3em}</style></head><body>"
             "<h1>Monocs weather%s</h1>",
             demo ? " (demo)" : "");
    size_t len = strlen(body);
    if (ok)
        snprintf(body + len, sizeof body - len,
                 "<p class=\"v\">%.1f &deg;C</p><p class=\"v\">%.0f %%</p><p class=\"v\">%.1f hPa</p>", t, h, p);
    else
        snprintf(body + len, sizeof body - len, "<p>cannot read the sensor</p>");
    strncat(body, "</body></html>\n", sizeof body - strlen(body) - 1);
    reply(c, "text/html; charset=utf-8", body);
}

// open the sensor and listen on port 8080; returns the listening socket or -1
static int open_server(int argc, char **argv)
{
    demo = argc > 1 && strcmp(argv[1], "--demo") == 0;
    if (!demo && bme280_open(SENSOR_BUS, SENSOR_ADDR) < 0) {
        perror("BME280 (try --demo without the sensor)");
        return -1;
    }
    int s = socket(AF_INET, SOCK_STREAM, 0);
    int one = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons(PORT), .sin_addr.s_addr = htonl(INADDR_ANY)};
    if (bind(s, (struct sockaddr *)&a, sizeof a) < 0 || listen(s, 4) < 0) {
        perror("listen");
        close(s);
        return -1;
    }
    return s;
}

int main(int argc, char **argv)
{
    int s = open_server(argc, argv);
    if (s < 0)
        return 1;
    printf("open http://<address of this Monocs>:%d/ in a browser (Ctrl-C to stop)\n", PORT);
    for (;;) {
        struct sockaddr_in from;
        socklen_t fl = sizeof from;
        int c = accept(s, (struct sockaddr *)&from, &fl);   // wait for a connection
        if (c < 0)
            continue;
        char ip[INET_ADDRSTRLEN];
        inet_ntop(AF_INET, &from.sin_addr, ip, sizeof ip);
        printf("request from %s\n", ip);
        handle(c);
        close(c);
    }
}

// ---- when running as a service (chapter 11; svc start weather): main is not used, these three are called ----
static int server = -1;

int service_start(int argc, char **argv)
{
    server = open_server(argc, argv);
    if (server < 0)
        return 1;
    fcntl(server, F_SETFL, O_NONBLOCK);        // do not wait in accept (so the other services are not held up)
    return 0;
}

int service_poll(void)
{
    int c = accept(server, NULL, NULL);        // -1 at once if nobody is connecting
    if (c < 0)
        return 0;                              // there was no work
    struct timeval limit = {1, 0};             // give up if no request arrives within 1 s
    setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, &limit, sizeof limit);
    handle(c);
    close(c);
    return 1;                                  // did some work
}

void service_stop(void)
{
    close(server);
    bme280_close();
}
