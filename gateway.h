/* Optional Linux FastCGI responder client. One fixed script per exact URL.
 * No shell, inherited CGI environment, arbitrary HTTP headers or automatic file dispatch. */
#include <sys/un.h>
#include "application.h"

typedef struct { const char *path, *socket_path, *script; int app; } Gateway;
static Gateway gateways[16];
static unsigned gateway_count, gateway_timeout = 2000, gateway_limit = 262144;

static int add_gateway(char *line, int app) {
    char *path = line;
    char *sock = path + strcspn(path, " \t");
    if (!*sock) return 0;
    *sock++ = 0;
    sock += strspn(sock, " \t");
    char *script = sock + strcspn(sock, " \t");
    if (!*script) return 0;
    *script++ = 0;
    script += strspn(script, " \t");
    if (!route_path(path) || !route_path(sock) || !route_path(script) ||
        strlen(sock) >= sizeof(((struct sockaddr_un *)0)->sun_path) ||
        !strcmp(path, "/api/status") || gateway_count >= 16)
        return 0;
    for (unsigned i = 0; i < gateway_count; i++)
        if (!strcmp(path, gateways[i].path))
            return 0;
    gateways[gateway_count++] = (Gateway){path, sock, script, app};
    if (app) app_count++;
    return 1;
}

static int validate_gateways(const char *directory) {
    char *base = realpath(directory, NULL);
    if (!base)
        return 0;
    size_t n = strlen(base);
    int ok = n > 1;
    for (unsigned i = 0; ok && i < gateway_count; i++) {
        const char *file = gateways[i].script;
        char *path = realpath(file, NULL);
        struct stat st;
        ok = path && !strcmp(path, file) &&
             (strncmp(base, path, n) || path[n] != '/') &&
             !stat(file, &st) && S_ISREG(st.st_mode) && st.st_nlink == 1 &&
             !(st.st_mode & (S_IWGRP | S_IWOTH));
        free(path);
    }
    free(base);
    return ok;
}

static int transfer(int fd, unsigned long long start, unsigned char *p, size_t n, int writing) {
    while (n) {
        unsigned long long elapsed = clock_ms() - start;
        if (elapsed >= gateway_timeout) return 0;
        struct pollfd wait = {fd, writing ? POLLOUT : POLLIN, 0};
        if (poll(&wait, 1, (int)(gateway_timeout - elapsed)) <= 0)
            return 0;
        ssize_t done = writing ? send(fd, p, n, 0) : recv(fd, p, n, 0);
        if (done <= 0) return 0;
        n -= (size_t)done;
        p += done;
    }
    return 1;
}

static size_t param(unsigned char *p, const char *key, const char *value) {
    size_t a = strlen(key), b = strlen(value);
    unsigned char *start = p;
    *p++ = (unsigned char)a;
    if (b >= 128) {
        *p++ = 0x80;
        *p++ = 0;
        *p++ = (unsigned char)(b >> 8);
    }
    *p++ = (unsigned char)b;
    memcpy(p, key, a);
    memcpy(p + a, value, b);
    return (size_t)(p - start) + a + b;
}

static int exchange(int fd, const Gateway *g, const char *query, int head, const AppRequest *a,
                    unsigned char *out, unsigned long long start) {
    struct sockaddr_un addr = {.sun_family = AF_UNIX};
    strcpy(addr.sun_path, g->socket_path);
    if (connect(fd, (struct sockaddr *)&addr, sizeof addr) < 0) return -1;
    /* Bounded by two 1023-byte paths, query <= 2048, authority <= 259,
     * one 128-byte session ID, form type <= 100 and fixed field names. */
    unsigned char req[8192] = {1,1,0,1,0,8,0,0,0,1,0,0,0,0,0,0,1,4,0,1};
    size_t n = 24;
    n += param(req+n, "GATEWAY_INTERFACE", "CGI/1.1");
    n += param(req+n, "SERVER_PROTOCOL", "HTTP/1.1");
    n += param(req+n, "REQUEST_METHOD", a->post ? "POST" : head ? "HEAD" : "GET");
    n += param(req+n, "SCRIPT_NAME", g->path);
    n += param(req+n, "SCRIPT_FILENAME", g->script);
    n += param(req+n, "QUERY_STRING", query);
    n += param(req+n, "REDIRECT_STATUS", "200");
#ifdef TINYC_TLS
    if (session) n += param(req+n, "HTTPS", "on");
#endif
    if (g->app) {
        n += param(req+n, "HTTP_HOST", app_origin+8);
        if (*a->cookie) n += param(req+n, "HTTP_COOKIE", a->cookie);
        if (a->post) {
            char length[16];
            snprintf(length, sizeof length, "%u", a->length);
            n += param(req+n, "CONTENT_TYPE", a->type);
            n += param(req+n, "CONTENT_LENGTH", length);
            n += param(req+n, "HTTP_ORIGIN", app_origin);
        }
    }
    req[20] = (unsigned char)((n-24) >> 8);
    req[21] = (unsigned char)(n-24);
    const unsigned char end[] = {1,4,0,1,0,0,0,0,1,5,0,1,0,0,0,0};
    memcpy(req+n, end, 8);
    if (!transfer(fd, start, req, n + 8, 1)) return -1;
    for (unsigned pos = 0; pos < a->length;) {
        unsigned size = a->length - pos;
        if (size > 32768) size = 32768;
        unsigned char h[8] = {1,5,0,1,(unsigned char)(size >> 8),(unsigned char)size,0,0};
        if (!transfer(fd, start, h, 8, 1) ||
            !transfer(fd, start, a->body + pos, size, 1)) return -1;
        pos += size;
    }
    memcpy(req, end+8, 8);
    if (!transfer(fd, start, req, 8, 1)) return -1;
    unsigned used = 0;
    for (int i = 0; i < 256; i++) {
        unsigned char h[8], discard[256];
        if (!transfer(fd, start, h, 8, 0) || h[0] != 1 || h[2] || h[3] != 1)
            return -1;
        unsigned length = h[4]*256u + h[5];
        if (h[1] == 3) {
            if (length != 8 || !transfer(fd, start, discard, 8, 0) ||
                memcmp(discard, "\0\0\0\0\0", 5))
                return -1;
            out[used] = 0;
            return (int)used;
        }
        if (h[1] == 6) {
            if (length > gateway_limit - used || !transfer(fd, start, out+used, length, 0))
                return -1;
            used += length;
        } else if (h[1] == 7) {
            while (length) {
                unsigned chunk = length > sizeof discard ? sizeof discard : length;
                if (!transfer(fd, start, discard, chunk, 0)) return -1;
                length -= chunk;
            }
        } else return -1;
        if (!transfer(fd, start, discard, h[6], 0)) return -1;
    }
    return -1;
}

/* Rebuild permitted headers. Never relay backend headers verbatim. */
static int gateway_output(Socket client, int head, char *data, int length) {
    char *body = strstr(data, "\r\n\r\n");
    if (!body || body - data > 8192) return 0;
    *body = 0;
    body += 4;
    const char *type = NULL, *location = NULL, *status = NULL;
    char cookie[256] = {0};
    unsigned retry = 0;
    for (char *line = data; line && *line;) {
        char *next = strstr(line, "\r\n");
        if (next) {
            *next = 0;
            next += 2;
        }
        char *value = strchr(line, ':');
        if (!value || strpbrk(line, "\r\n")) return 0;
        *value++ = 0;
        value += strspn(value, " \t");
        if (!ci_cmp(line, "Content-Type")) {
            if (type) return 0;
            value[strcspn(value, ";")] = 0;
            if (!ci_cmp(value, "text/html")) type = "text/html; charset=utf-8";
            else if (!ci_cmp(value, "text/plain")) type = "text/plain; charset=utf-8";
            else if (!ci_cmp(value, "application/json")) type = "application/json";
            else return 0;
        } else if (!ci_cmp(line, "Status")) {
            if (status) return 0;
            if (!strcmp(value, "200 OK") || !strcmp(value, "200")) status = "200 OK";
            else if (app_response && (!strncmp(value, "303 ", 4) || !strcmp(value, "303")))
                status = "303 See Other";
            else if (app_response && (!strcmp(value, "403") || !strncmp(value, "403 ", 4))) status = "403 Forbidden";
            else if (app_response && (!strcmp(value, "400") || !strncmp(value, "400 ", 4))) status = "400 Bad Request";
            else if (app_response && (!strcmp(value, "429") || !strncmp(value, "429 ", 4))) status = "429 Too Many Requests";
            else if (app_response && (!strcmp(value, "404") || !strncmp(value, "404 ", 4))) status = "404 Not Found";
            else if (app_response && (!strcmp(value, "503") || !strncmp(value, "503 ", 4))) status = "503 Service Unavailable";
            else if (app_response && (!strcmp(value, "422") || !strncmp(value, "422 ", 4))) status = "422 Unprocessable Content";
            else return 0;
        } else if (app_response && !ci_cmp(line, "Retry-After")) {
            if (retry || !number(value, 3600, &retry) || !retry) return 0;
        } else if (!ci_cmp(line, "Location")) {
            if (!app_response || location || strlen(value) > 512 || !route_path(value)) return 0;
            location = value;
        } else if (!ci_cmp(line, "Set-Cookie") && app_response) {
            if (*cookie || !session_output(value, cookie, sizeof cookie)) return 0;
        } else if (!ci_cmp(line, "Content-Encoding") || !ci_cmp(line, "Transfer-Encoding"))
            return 0;
        line = next;
    }
    if (!status) status = "200 OK";
    if (!!location != !strcmp(status, "303 See Other")) return 0;
    char fields[800];
    if (location) {
        snprintf(fields, sizeof fields, "%sLocation: %s\r\n", cookie, location);
        respond(client, head, status, "text/plain", "", 0, fields, 0);
    } else {
        if (!type) return 0;
        if (!strcmp(status, "429 Too Many Requests"))
            snprintf(fields, sizeof fields, "%sRetry-After: %u\r\n", cookie, retry ? retry : 60);
        else
            snprintf(fields, sizeof fields, "%s", cookie);
        respond(client, head, status, type, body, length - (int)(body-data), fields, 0);
    }
    return 1;
}

static int gateway_request(Socket client, int head, const char *path, const char *query, AppRequest *a) {
    for (unsigned i = 0; i < gateway_count; i++) {
        const Gateway *g = &gateways[i];
        if (strcmp(path, g->path)) continue;
        if (a->post && !g->app) return 0;
        app_response = g->app;
        if (query && strlen(query) > 2048) {
            error_page(client, head, 0, "414 URI Too Long", "Use a shorter query.", "");
            return 1;
        }
        if (g->app && !prepare_application(client, head, a)) return 1;
        unsigned long long start = clock_ms();
        unsigned char *out = malloc(gateway_limit + 1);
        int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
        int n = out && fd >= 0 ? exchange(fd, g, query ? query : "", head, a, out, start) : -1;
        if (a->body) OPENSSL_cleanse(a->body, a->length);
        free(a->body);
        if (fd >= 0) close(fd);
        if (n < 0 || !gateway_output(client, head, (char *)out, n)) {
            int timeout = clock_ms() - start >= gateway_timeout;
            error_page(client, head, 0, timeout ? "504 Gateway Timeout" : "502 Bad Gateway",
                       "The application did not return a usable response.", "");
        }
        free(out);
        return 1;
    }
    return 0;
}
