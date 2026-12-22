#define _POSIX_C_SOURCE 200809L
#define _CRT_SECURE_NO_WARNINGS
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#include <winsock2.h>
#include <ws2tcpip.h>
typedef SOCKET Socket;
#define CLOSE closesocket
#else
#include <arpa/inet.h>
#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <sys/time.h>
#include <unistd.h>
typedef int Socket;
#define CLOSE close
#define INVALID_SOCKET (-1)
#endif

static time_t started;
#ifdef _WIN32
static unsigned long long requests;
#else
static atomic_ullong requests;
#endif

#include "sites.h"

static unsigned long long clock_ms(void) {
#ifdef _WIN32
    return GetTickCount64();
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (unsigned long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
#endif
}

static int remaining(Socket client, int option, unsigned long long start) {
    unsigned long long elapsed = clock_ms() - start;
    if (elapsed >= 3000)
        return 0;
    int ms = 3000 - (int)elapsed;
#ifdef _WIN32
    DWORD timeout = (DWORD)ms;
#else
    struct timeval timeout = {ms / 1000, (ms % 1000) * 1000};
#endif
    return setsockopt(client, SOL_SOCKET, option, (const char *)&timeout, sizeof timeout) == 0;
}

static int write_all(Socket client, const char *data, int size) {
    unsigned long long start = clock_ms();
    while (size > 0) {
        if (!remaining(client, SO_SNDTIMEO, start))
            return 0;
        int n = (int)send(client, data, size, 0);
        if (n <= 0)
            return 0;
        data += n;
        size -= n;
    }
    return 1;
}

static void reply(Socket client, int head, const char *status, const char *type, const char *body,
                  int length) {
    char header[1024];
    int n = snprintf(header, sizeof header,
                     "HTTP/1.1 %s\r\nServer: TinyC\r\nContent-Type: %s\r\n"
                     "Content-Length: %d\r\nConnection: close\r\nCache-Control: no-store\r\n"
                     "Content-Security-Policy: default-src 'self'; img-src 'self' data:; "
                     "frame-ancestors 'none'; base-uri 'none'; form-action 'none'\r\n"
                     "Referrer-Policy: no-referrer\r\n"
                     "Allow: GET, HEAD\r\nX-Content-Type-Options: nosniff\r\n\r\n",
                     status, type, length);
    if (n <= 0 || (size_t)n >= sizeof header)
        return;
    if (write_all(client, header, n) && !head)
        write_all(client, body, length);
}

#include "request.h"

#ifndef _WIN32
// A fixed pool limits concurrent work and memory use.
static void *worker(void *arg) {
    const Socket listener = *(Socket *)arg;

    for (;;) {
        Socket client = accept(listener, NULL, NULL);
        if (client < 0) {
            if (errno != EINTR)
                sleep(1);
            continue;
        }
        serve(client);
        CLOSE(client);
    }
    return NULL;
}
#endif

static void usage(void) {
    puts("Usage: tinyc [--bind IPv4] [--port 1-65535] [--root DIR | --site HOST DIR ...] "
         "[--status] [--check]\n"
         "Defaults: 127.0.0.1:8787. Serves plain HTTP from ./public.");
}

int main(int argc, char **argv) {
    const char *host = "127.0.0.1";
    unsigned long port = 8787;
    const char *root = NULL;
    int check_only = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--help")) {
            usage();
            return 0;
        } else if (!strcmp(argv[i], "--root") && i + 1 < argc && !site_count && !root) {
            root = argv[++i];
        } else if (!strcmp(argv[i], "--site") && i + 2 < argc && !root && site_count < MAX_SITES) {
            const char *name = argv[++i];
            if (!valid_host(name))
                return 2;
            for (int j = 0; j < site_count; j++)
                if (!ci_cmp(name, sites[j].name))
                    return 2;
            sites[site_count++] = (Site){name, argv[++i]};
        } else if (!strcmp(argv[i], "--check")) {
            check_only = 1;
        } else if (!strcmp(argv[i], "--status")) {
            status_enabled = 1;
        } else if (!strcmp(argv[i], "--bind") && i + 1 < argc) {
            host = argv[++i];
        } else if (!strcmp(argv[i], "--port") && i + 1 < argc) {
            const char *value = argv[++i];
            port = strtoul(value, NULL, 10);
            if (!port || port > 65535 || strspn(value, "0123456789") != strlen(value)) {
                usage();
                return 2;
            }
        } else {
            usage();
            return 2;
        }
    }
    if (!site_count) {
        if (!root && !strncmp(host, "127.", 4))
            status_enabled = 1;
        sites[site_count++] = (Site){NULL, root ? root : "public"};
    } else if (status_enabled) {
        fprintf(stderr, "Status unavailable in multi-site mode\n");
        return 2;
    }
    if (!load_assets())
        return 1;
#ifdef _WIN32
    WSADATA ws;
    if (WSAStartup(MAKEWORD(2, 2), &ws))
        return 1;

#else
    signal(SIGPIPE, SIG_IGN);

#endif
    Socket listener = socket(AF_INET, SOCK_STREAM, 0);
    if (listener == INVALID_SOCKET)
        return 1;
#ifndef _WIN32
    int yes = 1;
    setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof yes);
#endif
    struct sockaddr_in addr = {0};
    addr.sin_family = AF_INET;
    addr.sin_port = htons((unsigned short)port);
    if (inet_pton(AF_INET, host, &addr.sin_addr) != 1) {
        fprintf(stderr, "Invalid IPv4 address: %s\n", host);
        CLOSE(listener);
        return 2;
    }
    if (check_only) {
        CLOSE(listener);
        return 0;
    }
    if (bind(listener, (struct sockaddr *)&addr, sizeof addr) || listen(listener, 128)) {
        fprintf(stderr, "Cannot listen on %s:%lu\n", host, port);
        return 1;
    }
    started = time(NULL);
    printf("TinyC listening at http://%s:%lu\n", host, port);
    fflush(stdout);
#ifndef _WIN32
    pthread_t threads[3];
    for (size_t i = 0; i < 3; i++)
        if (pthread_create(&threads[i], NULL, worker, &listener) != 0)
            return 1;
    worker(&listener);
#else
    for (;;) {
        Socket client = accept(listener, NULL, NULL);
        if (client == INVALID_SOCKET)
            continue;
        serve(client);
        CLOSE(client);
    }
#endif
}
