#define _POSIX_C_SOURCE 200809L
#define _CRT_SECURE_NO_WARNINGS
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
typedef SOCKET Socket;
#define CLOSE closesocket
#else
#include <arpa/inet.h>
#include <sys/time.h>
#include <unistd.h>
#include <signal.h>
#include <pthread.h>
#include <stdatomic.h>
#include <errno.h>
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

// Only these three files are served. Never open a path supplied by a client.
static const struct { const char *url, *file, *mime; } routes[] = {
    {"/", "public/index.html", "text/html; charset=utf-8"},
    {"/style.css", "public/style.css", "text/css"},
    {"/app.js", "public/app.js", "text/javascript"}
};

#define ROUTE_COUNT (sizeof routes / sizeof routes[0])
#define MAX_FILE (1024 * 1024)
static struct { char data[MAX_FILE + 1]; int size; } assets[ROUTE_COUNT];

// Read once before starting the workers. No file paths come from the network.
static int load_assets(void) {
    for (size_t i = 0; i < ROUTE_COUNT; i++) {
        FILE *file = fopen(routes[i].file, "rb");
        if (!file) {
            perror(routes[i].file);
            return 0;
        }
        size_t n = fread(assets[i].data, 1, sizeof assets[i].data, file);
        int failed = ferror(file) || n > MAX_FILE;
        fclose(file);
        if (failed) {
            fprintf(stderr, "Cannot read %s (maximum 1 MiB)\n", routes[i].file);
            return 0;
        }
        assets[i].size = (int)n;
    }
    return 1;
}

static int write_all(Socket client, const char *data, int size) {
    while (size > 0) {
        int n = (int)send(client, data, size, 0);
        if (n <= 0) return 0;
        data += n;
        size -= n;
    }
    return 1;
}

static void reply(Socket client, int head, const char *status,
                  const char *type, const char *body, int length) {
    char header[1024];
    int n = snprintf(header, sizeof header,
        "HTTP/1.1 %s\r\nServer: TinyC/1.1\r\nContent-Type: %s\r\n"
        "Content-Length: %d\r\nConnection: close\r\nCache-Control: no-store\r\n"
        "Content-Security-Policy: default-src 'self'; img-src 'self' data:; "
        "frame-ancestors 'none'; base-uri 'none'; form-action 'none'\r\n"
        "Referrer-Policy: no-referrer\r\n"
        "Allow: GET, HEAD\r\nX-Content-Type-Options: nosniff\r\n\r\n",
        status, type, length);
    if (n <= 0 || (size_t)n >= sizeof header) return;
    if (write_all(client, header, n) && !head) write_all(client, body, length);
}

static void serve(Socket client) {
    char input[8192] = {0}, method[16], path[2048], version[16];
    int used = 0;
    while (!strstr(input, "\r\n\r\n")) {
        if (used == 8191) {
            reply(client,0,"431 Request Header Fields Too Large","text/plain","Headers too large",17);
            return;
        }
        int n = (int)recv(client, input + used, 8191 - used, 0);
        if (n <= 0) return;
        if (memchr(input, 0, (size_t)n)) {
            reply(client,0,"400 Bad Request","text/plain","Bad request",11);
            return;
        }
        used += n;
    }
    char *line_end = strstr(input, "\r\n");
    *line_end = 0;
    char extra;
    if (sscanf(input, "%15s %2047s %15s %c", method, path, version, &extra) != 3 ||
        path[0] != '/' ||
        (strcmp(version,"HTTP/1.1") && strcmp(version,"HTTP/1.0"))) {
        reply(client,0,"400 Bad Request","text/plain","Bad request",11);
        return;
    }
    int head = !strcmp(method, "HEAD");
    if (!head && strcmp(method, "GET")) {
        reply(client,0,"405 Method Not Allowed","text/plain","GET or HEAD",11);
        return;
    }
    unsigned long long count = ++requests;
    path[strcspn(path,"?")] = 0;
    if (!strcmp(path,"/api/status")) {
        char json[160];
        int n = snprintf(json,sizeof json,
            "{\"server\":\"TinyC/1.1\",\"requests\":%llu,\"uptime\":%.0f}",
            count, difftime(time(NULL),started));
        reply(client,head,"200 OK","application/json",json,n);
        return;
    }
    if (!strcmp(path,"/index.html")) strcpy(path,"/");
    for (size_t i=0; i<ROUTE_COUNT; i++) {
        if (strcmp(path,routes[i].url)) continue;
        reply(client,head,"200 OK",routes[i].mime,assets[i].data,assets[i].size);
        return;
    }
    reply(client,head,"404 Not Found","text/plain","Not found",9);
}

#ifndef _WIN32
// A fixed pool limits concurrent work and memory use.
static void *worker(void *arg) {
    const Socket listener = *(Socket *)arg;
    const struct timeval timeout = {3,0};
    for (;;) {
        Socket client = accept(listener,NULL,NULL);
        if (client < 0) {
            if (errno != EINTR) sleep(1);
            continue;
        }
        if (setsockopt(client,SOL_SOCKET,SO_RCVTIMEO,&timeout,sizeof timeout)==0 &&
            setsockopt(client,SOL_SOCKET,SO_SNDTIMEO,&timeout,sizeof timeout)==0)
            serve(client);
        CLOSE(client);
    }
    return NULL;
}
#endif

static void usage(void) {
    puts("Usage: tinyc [--bind IPv4] [--port 1-65535]\n"
         "Defaults: 127.0.0.1:8787. Serves plain HTTP from ./public.");
}

int main(int argc, char **argv) {
    const char *host = "127.0.0.1";
    unsigned long port = 8787;
    for (int i=1; i<argc; i++) {
        if (!strcmp(argv[i], "--help")) {
            usage();
            return 0;
        } else if (!strcmp(argv[i], "--bind") && i+1<argc) {
            host = argv[++i];
        } else if (!strcmp(argv[i], "--port") && i+1<argc) {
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
    if (!load_assets()) return 1;
#ifdef _WIN32
    WSADATA ws;
    if (WSAStartup(MAKEWORD(2,2),&ws)) return 1;
    DWORD timeout = 3000;
#else
    signal(SIGPIPE,SIG_IGN);

#endif
    Socket listener = socket(AF_INET,SOCK_STREAM,0);
    if (listener == INVALID_SOCKET) return 1;
#ifndef _WIN32
    int yes = 1;
    setsockopt(listener,SOL_SOCKET,SO_REUSEADDR,&yes,sizeof yes);
#endif
    struct sockaddr_in addr = {0};
    addr.sin_family = AF_INET;
    addr.sin_port = htons((unsigned short)port);
    if (inet_pton(AF_INET, host, &addr.sin_addr) != 1) {
        fprintf(stderr,"Invalid IPv4 address: %s\n",host);
        CLOSE(listener);
        return 2;
    }
    if (bind(listener,(struct sockaddr *)&addr,sizeof addr) || listen(listener,128)) {
        fprintf(stderr,"Cannot listen on %s:%lu\n",host,port);
        return 1;
    }
    started = time(NULL);
    printf("TinyC listening at http://%s:%lu\n",host,port);
    fflush(stdout);
#ifndef _WIN32
    pthread_t threads[3];
    for (size_t i=0;i<3;i++)
        if (pthread_create(&threads[i],NULL,worker,&listener)!=0) return 1;
    worker(&listener);
#else
    for (;;) {
        Socket client = accept(listener,NULL,NULL);
        if (client == INVALID_SOCKET) continue;
        setsockopt(client,SOL_SOCKET,SO_RCVTIMEO,(const char *)&timeout,sizeof timeout);
        setsockopt(client,SOL_SOCKET,SO_SNDTIMEO,(const char *)&timeout,sizeof timeout);
        serve(client);
        CLOSE(client);
    }
#endif
}
