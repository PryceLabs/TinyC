/* A single bounded, bodyless HTTP request per connection. */
static int valid_host(const char *s) {
    if (!*s || strlen(s) > 253)
        return 0;
    size_t label = 0;
    for (const char *p = s; *p; p++) {
        if (*p == '.') {
            if (!label || p[-1] == '-')
                return 0;
            label = 0;
        } else if ((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') ||
                   (*p >= '0' && *p <= '9') || (*p == '-' && label)) {
            if (++label > 63)
                return 0;
        } else
            return 0;
    }
    return label && s[strlen(s) - 1] != '-';
}

static int parse_headers(char *line, int http11, int *site) {
    char *host = NULL;
    int length_seen = 0;
    for (int fields = 0; *line != '\r'; fields++) {
        char *end = strstr(line, "\r\n");
        if (!end || fields >= 64)
            return 0;
        *end = 0;
        char *value = strchr(line, ':');
        if (!value || line == value)
            return 0;
        *value++ = 0;
        if (line[strspn(line, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789!#$%&'"
                              "*+-.^_\x60|~")])
            return 0;
        for (unsigned char *c = (unsigned char *)value; *c; c++)
            if ((*c < 32 && *c != '\t') || *c == 127)
                return 0;
        while (*value == ' ' || *value == '\t')
            value++;
        char *tail = end;
        while (tail > value && (tail[-1] == ' ' || tail[-1] == '\t'))
            *--tail = 0;
        if (!ci_cmp(line, "Host")) {
            if (host)
                return 0;
            host = value;
            char *port = strchr(host, ':');
            if (port) {
                *port++ = 0;
                if (!*port || strlen(port) > 5 || port[strspn(port, "0123456789")] || !atoi(port) ||
                    atoi(port) > 65535)
                    return 0;
            }
            if (!valid_host(host))
                return 0;
        } else if (!ci_cmp(line, "Transfer-Encoding") || !ci_cmp(line, "Expect"))
            return 0;
        else if (!ci_cmp(line, "Content-Length") && (length_seen++ || strcmp(value, "0")))
            return 0;
        line = end + 2;
    }
    if (line[1] != '\n' || (!host && (http11 || sites[0].name)))
        return 0;
    *site = -1;
    for (int i = 0; i < site_count; i++) {
        if (!sites[i].name || !ci_cmp(host, sites[i].name)) {
            *site = i;
            break;
        }
    }
    return 1;
}

static void serve(Socket client, unsigned ip) {
    char input[8192] = {0};
    size_t used = 0;
    unsigned long long start = clock_ms();
    while (!strstr(input, "\r\n\r\n")) {
        if (used == sizeof input - 1) {
            reply(client, 0, "431 Request Header Fields Too Large", "text/plain",
                  "Headers too large", 17);
            return;
        }
        if (!remaining(client, SO_RCVTIMEO, start))
            return;
        int n = (int)recv(client, input + used, (int)(sizeof input - 1 - used), 0);
        if (n <= 0)
            return;
        if (memchr(input, 0, (size_t)n))
            goto bad;
        used += (size_t)n;
    }
    char *end = strstr(input, "\r\n");
    *end = 0;
    char *path = strchr(input, ' ');
    if (!path || path == input)
        goto bad;
    *path++ = 0;
    if (input[strspn(input, "ABCDEFGHIJKLMNOPQRSTUVWXYZ")])
        goto bad;
    char *version = strchr(path, ' ');
    if (!version || *path != '/')
        goto bad;
    *version++ = 0;
    if (strcmp(version, "HTTP/1.1") && strcmp(version, "HTTP/1.0"))
        goto bad;
    for (unsigned char *c = (unsigned char *)path; *c; c++)
        if (*c < 33 || *c > 126 || *c == '#')
            goto bad;
    int site;
    int head = !strcmp(input, "HEAD");
    if (!parse_headers(end + 2, !strcmp(version, "HTTP/1.1"), &site))
        goto bad;
    if (!allowed(ip)) {
        reply(client, head, "429 Too Many Requests", "text/plain", "Too many requests", 17);
        return;
    }
    if (site < 0) {
        reply(client, head, "421 Misdirected Request", "text/plain", "Unknown host", 12);
        return;
    }
    if (!head && strcmp(input, "GET")) {
        reply(client, 0, "405 Method Not Allowed", "text/plain", "GET or HEAD", 11);
        return;
    }
    unsigned long long count = ++requests;
    path[strcspn(path, "?")] = 0;
    if (status_enabled && !strcmp(path, "/api/status")) {
        char json[160];
        int n = snprintf(json, sizeof json,
                         "{\"server\":\"TinyC/" TINYC_VERSION "\",\"requests\":%llu,\"uptime\":%.0f}", count,
                         difftime(time(NULL), started));
        if (n > 0 && n < (int)sizeof json)
            reply(client, head, "200 OK", "application/json", json, n);
        return;
    }
    char index[PATH_CAP];
    if (path[strlen(path) - 1] == '/') {
        if (snprintf(index, sizeof index, "%sindex.html", path) >= (int)sizeof index) {
            reply(client, head, "414 URI Too Long", "text/plain", "URI too long", 12);
            return;
        }
        path = index;
    }
    const Asset *asset = lookup(site, path);
    if (asset) {
        reply(client, head, "200 OK", asset->type, asset->data, asset->size);
        return;
    }
    asset = lookup(site, "/404.html");
    if (asset)
        reply(client, head, "404 Not Found", asset->type, asset->data, asset->size);
    else
        reply(client, head, "404 Not Found", "text/plain", "Not found", 9);
    return;
bad:
    reply(client, 0, "400 Bad Request", "text/plain", "Bad request", 11);
}
