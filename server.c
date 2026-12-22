#define _POSIX_C_SOURCE 200809L
#define _CRT_SECURE_NO_WARNINGS
#include <stdio.h>
#include <string.h>
#include <time.h>
#ifdef _WIN32
#include <winsock2.h>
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
    char header[512];
    int n = snprintf(header, sizeof header,
        "HTTP/1.1 %s\r\nServer: TinyC/1.0\r\nContent-Type: %s\r\n"
        "Content-Length: %d\r\nConnection: close\r\nCache-Control: no-store\r\n"
        "Allow: GET, HEAD\r\nX-Content-Type-Options: nosniff\r\n\r\n",
        status, type, length);
    if (n <= 0 || (size_t)n >= sizeof header) return;
    if (write_all(client, header, n) && !head) write_all(client, body, length);
}

static void serve(Socket client) {
    char input[8192] = {0}, method[16], path[2048], version[16];
    int used = 0;
    while (!strstr(input, "\r\n\r\n")) {
        if (used == 8191) return;
        int n = (int)recv(client, input + used, 8191 - used, 0);
        if (n <= 0) return;
        used += n;
    }
    if (sscanf(input, "%15s %2047s %15s", method, path, version) != 3 ||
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
            "{\"server\":\"TinyC/1.0\",\"requests\":%llu,\"uptime\":%.0f}",
            count, difftime(time(NULL),started));
        reply(client,head,"200 OK","application/json",json,n);
        return;
    }
    if (!strcmp(path,"/index.html")) strcpy(path,"/");
    for (size_t i=0; i<sizeof routes / sizeof routes[0]; i++) {
        if (strcmp(path,routes[i].url)) continue;
        FILE *file = fopen(routes[i].file,"rb");
        if (!file) break;
#ifdef _WIN32
        static char data[1024*1024 + 1];
#else
        static _Thread_local char data[1024*1024 + 1];
#endif
        int n = (int)fread(data,1,sizeof data,file);
        int failed = ferror(file) || n > 1024*1024;
        fclose(file);
        if (failed) reply(client,head,"500 Internal Server Error","text/plain","File error",10);
        else reply(client,head,"200 OK",routes[i].mime,data,n);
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

int main(void) {
#ifdef _WIN32
    WSADATA ws;
    if (WSAStartup(MAKEWORD(2,2),&ws)) return 1;
    DWORD timeout = 3000;
#else
    signal(SIGPIPE,SIG_IGN);

#endif
    Socket listener = socket(AF_INET,SOCK_STREAM,0);
#ifndef _WIN32
    int yes = 1;
    setsockopt(listener,SOL_SOCKET,SO_REUSEADDR,&yes,sizeof yes);
#endif
    struct sockaddr_in addr = {0};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(8787);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(listener,(struct sockaddr *)&addr,sizeof addr) || listen(listener,32)) {
        fprintf(stderr,"Cannot listen on 127.0.0.1:8787\n");
        return 1;
    }
    started = time(NULL);
    puts("TinyC listening at http://127.0.0.1:8787");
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
