#define _XOPEN_SOURCE 700
#define _POSIX_C_SOURCE 200809L
#define TINYC_VERSION "1.8.0"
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
#include <poll.h>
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
    return (unsigned long long)ts.tv_sec * 1000 + (unsigned long long)ts.tv_nsec / 1000000;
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

#ifdef TINYC_TLS
#include "tls.h"
#endif

static int write_all(Socket client, const char *data, int size) {
    unsigned long long start = clock_ms();
    while (size > 0) {
        int n;
#ifdef TINYC_TLS
        if (session)
            n = tls_io(client, start, NULL, data, size);
        else
#endif
        {
            if (!remaining(client, SO_SNDTIMEO, start))
                return 0;
#ifdef _WIN32
            n = send(client, data, size, 0);
#else
            n = (int)send(client, data, (size_t)size, 0);
#endif
        }
        if (n <= 0)
            return 0;
        data += n;
        size -= n;
    }
    return 1;
}

static int allowed(unsigned ip);
static _Thread_local unsigned response_code;
static _Thread_local int reuse, app_response;
static int hide_server;
static void error_page(Socket, int, int, const char *, const char *, const char *);
static void respond(Socket client, int head, const char *status, const char *type, const char *body,
                    int length, const char *extra, int cacheable) {
    response_code = (unsigned)atoi(status);
    char header[2048];
    const char *transport = "";
#ifdef TINYC_TLS
    if (session)
        transport = hsts_header;
#endif
    int n = snprintf(header, sizeof header,
                     "HTTP/1.1 %s\r\n%s%sContent-Type: %s\r\n"
                     "Content-Length: %d\r\nConnection: %s\r\n%sCache-Control: %s\r\n"
                     "Content-Security-Policy: default-src 'self'; img-src 'self' data:; "
                     "frame-ancestors 'none'; base-uri 'none'; form-action '%s'\r\n"
                     "Referrer-Policy: %s\r\n"
                     "Allow: GET, HEAD%s\r\nX-Content-Type-Options: nosniff\r\n\r\n",
                     status, transport, hide_server ? "" : "Server: TinyC\r\n", type, length,
                     reuse ? "keep-alive" : "close", extra, cacheable ? "private, no-cache" : "no-store",
                     app_response ? "self" : "none", app_response ? "strict-origin" : "no-referrer",
                     app_response ? ", POST" : "");
    if (n <= 0 || (size_t)n >= sizeof header) {
        if (response_code != 500)
            error_page(client, head, -1, "500 Internal Server Error",
                       "The server could not prepare the response.", "");
        return;
    }
    if (!write_all(client, header, n) ||
        (!head && response_code != 304 && !write_all(client, body, length)))
        reuse = 0;
}


/* Only fixed server strings enter the fallback HTML. No request data or diagnostics. */
static void error_page(Socket client, int head, int site, const char *status,
                       const char *message, const char *extra) {
    reuse = 0;
    char path[] = "/000.html";
    memcpy(path + 1, status, 3);
    const Asset *custom = site >= 0 ? lookup(site, path) : NULL;
    if (custom) {
        respond(client, head, status, custom->type, custom->data, custom->size, extra, 0);
        return;
    }
    char html[640];
    int n = snprintf(html, sizeof html,
        "<!doctype html><html lang=\"en\"><meta charset=\"utf-8\">"
        "<meta name=\"viewport\" content=\"width=device-width, initial-scale=1\">"
        "<meta name=\"color-scheme\" content=\"light dark\"><title>%s</title>"
        "<main><h1>%s</h1><p>%s</p></main><hr><footer>TinyC</footer></html>\n",
        status, status, message);
    if (n > 0 && (size_t)n < sizeof html)
        respond(client, head, status, "text/html; charset=utf-8", html, n, extra, 0);
    else
        respond(client, head, status, "text/plain", status, (int)strlen(status), extra, 0);
}

static int valid_host(const char *s);
#include "config.h"
#include "limits.h"
#ifndef _WIN32
static volatile sig_atomic_t draining;
#endif
#include "request.h"

#ifndef _WIN32
static void drain(int sig) {
    (void)sig;
    draining = 1;
}
static int supervised;
#endif

static Socket accept_client(Socket listener) {
    struct sockaddr_in peer = {0};
#ifdef _WIN32
    int size = sizeof peer;
#else
    socklen_t size = sizeof peer;
#endif
    Socket client = accept(listener, (struct sockaddr *)&peer, &size);
    if (client == INVALID_SOCKET)
        return client;
    response_code = 0;
#ifdef TINYC_TLS
    if (!tls_context || tls_open(client, clock_ms()))
#endif
        serve(client, ntohl(peer.sin_addr.s_addr));
#ifdef TINYC_TLS
    tls_close();
#endif
    CLOSE(client);
    return client;
}

#ifndef _WIN32
// A fixed pool limits concurrent work and memory use.
static void *worker(void *arg) {
    const Socket listener = *(Socket *)arg;

    for (;;) {
        if (supervised) {
            struct pollfd p = {listener, POLLIN, 0};
            if (draining)
                break;
            if (poll(&p, 1, 100) <= 0 || draining)
                continue;
        }
        Socket client = accept_client(listener);
        if (client < 0) {
            if (errno != EINTR && errno != EAGAIN)
                sleep(1);
            continue;
        }
    }
    return NULL;
}
#endif

static void usage(void) {
    puts("Usage: tinyc [--config FILE] [--check]\n"
         "   or: tinyc [--bind IPv4] [--port PORT] [--root DIR | --site HOST DIR ...]\n"
         "             [--rate N] [--burst N] [--log off|errors|all] [--status] [--check]\n"
         "             [--maintenance SECONDS] [--keepalive N] [--idle-ms N]\n"
         "             [--rewrite FROM TO] [--precompressed on|off] [--hide-server on|off]\n"
         "             [--allow IPv4/CIDR] [--deny IPv4/CIDR]\n"
#ifdef TINYC_TLS
         "             [--tls-cert CHAIN.pem --tls-key KEY.pem] [--tls-min 1.2|1.3] [--hsts SECONDS]\n"
#endif
         "   or: tinyc --help | --version\n"
         "Defaults: 127.0.0.1:8787. Plain HTTP from ./public.");
}

int main(int argc, char **argv) {
    if (argc == 2 && !strcmp(argv[1], "--version")) {
        puts("TinyC/" TINYC_VERSION);
        return 0;
    }
    if (argc == 2 && !strcmp(argv[1], "--help")) {
        usage();
        return 0;
    }
    if (!configure(argc, argv)) {
        usage();
        return 2;
    }
    const char *scheme = "http";
#ifdef TINYC_TLS
    if (cert_path || key_path) {
        if (!tls_init())
            return 1;
        scheme = "https";
    }
#endif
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
#ifndef _WIN32
    const char *inherited = getenv("TINYC_LISTEN_FD");
    int ready_fd = -1;
    if (inherited) {
        unsigned fd, ready;
        const char *pipe_fd = getenv("TINYC_READY_FD");
        if (!pipe_fd || !number(inherited, 1048576, &fd) || !number(pipe_fd, 1048576, &ready)
            || fd < 3 || ready < 3 || fd == ready)
            return 1;
        CLOSE(listener);
        listener = (int)fd;
        ready_fd = (int)ready;
        struct sockaddr_in actual = {0};
        socklen_t size = sizeof actual;
        int flags = fcntl(listener, F_GETFL);
        if (getsockname(listener, (struct sockaddr *)&actual, &size) ||
            actual.sin_family != AF_INET || actual.sin_port != addr.sin_port ||
            actual.sin_addr.s_addr != addr.sin_addr.s_addr || flags < 0 ||
            !(flags & O_NONBLOCK) || signal(SIGUSR1, drain) == SIG_ERR)
            return 1;
        supervised = 1;
    } else
#endif
    if (bind(listener, (struct sockaddr *)&addr, sizeof addr) || listen(listener, 128)) {
        fprintf(stderr, "Cannot listen on %s:%lu\n", host, port);
        return 1;
    }
    started = time(NULL);
    printf("TinyC listening at %s://%s:%lu\n", scheme, host, port);
    fflush(stdout);
#ifndef _WIN32
    pthread_t threads[3];
    for (size_t i = 0; i < 3; i++)
        if (pthread_create(&threads[i], NULL, worker, &listener) != 0)
            return 1;
    if (supervised) {
        if (write(ready_fd, "1", 1) != 1)
            return 1;
        close(ready_fd);
    }
    worker(&listener);
    for (size_t i = 0; i < 3; i++)
        pthread_join(threads[i], NULL);
#else
    for (;;) {
        Socket client = accept_client(listener);
        if (client == INVALID_SOCKET)
            continue;
    }
#endif
    return 0;
}
