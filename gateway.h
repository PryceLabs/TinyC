/* Optional Linux FastCGI responder client. One fixed script per exact URL.
 * No shell, inherited CGI environment, arbitrary HTTP headers or upload bodies. */
#include <sys/un.h>

typedef struct { const char *path, *socket_path, *script; } Gateway;
static Gateway gateways[16];
static unsigned gateway_count, gateway_timeout = 2000, gateway_limit = 262144;

static int add_gateway(char *line) {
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
    gateways[gateway_count++] = (Gateway){path, sock, script};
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

static int exchange(int fd, const Gateway *g, const char *query, int head,
                    unsigned char *out, unsigned long long start) {
    struct sockaddr_un addr = {.sun_family = AF_UNIX};
    strcpy(addr.sun_path, g->socket_path);
    if (connect(fd, (struct sockaddr *)&addr, sizeof addr) < 0) return -1;
    /* BEGIN_REQUEST, PARAMS, empty PARAMS and empty STDIN. */
    unsigned char req[8192] = {1,1,0,1,0,8,0,0,0,1,0,0,0,0,0,0,1,4,0,1};
    size_t n = 24;
    n += param(req+n, "GATEWAY_INTERFACE", "CGI/1.1");
    n += param(req+n, "SERVER_PROTOCOL", "HTTP/1.1");
    n += param(req+n, "REQUEST_METHOD", head ? "HEAD" : "GET");
    n += param(req+n, "SCRIPT_NAME", g->path);
    n += param(req+n, "SCRIPT_FILENAME", g->script);
    n += param(req+n, "QUERY_STRING", query);
    n += param(req+n, "REDIRECT_STATUS", "200");
#ifdef TINYC_TLS
    if (session) n += param(req+n, "HTTPS", "on");
#endif
    req[20] = (unsigned char)((n-24) >> 8);
    req[21] = (unsigned char)(n-24);
    const unsigned char end[] = {1,4,0,1,0,0,0,0,1,5,0,1,0,0,0,0};
    memcpy(req+n, end, sizeof end);
    if (!transfer(fd, start, req, n + sizeof end, 1)) return -1;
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

/* Only accept successful text/JSON responses. Never relay backend headers verbatim. */
static int gateway_output(Socket client, int head, char *data, int length) {
    char *body = strstr(data, "\r\n\r\n");
    if (!body || body - data > 8192) return 0;
    *body = 0;
    body += 4;
    const char *type = NULL;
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
        } else if ((!ci_cmp(line, "Status") && strcmp(value, "200 OK") && strcmp(value, "200")) ||
                   !ci_cmp(line, "Location") || !ci_cmp(line, "Content-Encoding") ||
                   !ci_cmp(line, "Transfer-Encoding")) return 0;
        line = next;
    }
    if (!type) return 0;
    respond(client, head, "200 OK", type, body, length - (int)(body-data), "", 0);
    return 1;
}

static int gateway_request(Socket client, int head, const char *path, const char *query) {
    for (unsigned i = 0; i < gateway_count; i++) {
        const Gateway *g = &gateways[i];
        if (strcmp(path, g->path)) continue;
        if (query && strlen(query) > 2048) {
            error_page(client, head, 0, "414 URI Too Long", "Use a shorter query.", "");
            return 1;
        }
        unsigned long long start = clock_ms();
        unsigned char *out = malloc(gateway_limit + 1);
        int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
        int n = out && fd >= 0 ? exchange(fd, g, query ? query : "", head, out, start) : -1;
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
