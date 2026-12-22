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

typedef struct {
    const char *validator, *range;
    int ignore_range;
} Conditions;

static int parse_headers(char *line, int http11, int *site, Conditions *cond) {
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
        } else if (!ci_cmp(line, "If-None-Match")) {
            cond->validator = cond->validator ? "" : value;
        } else if (!ci_cmp(line, "Range")) {
            if (cond->range)
                cond->ignore_range = 1;
            cond->range = value;
        } else if (!ci_cmp(line, "If-Range")) {
            /* A weak validator cannot authorize a partial transfer. */
            cond->ignore_range = 1;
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

static int matches(const char *s, const char *tag) {
    if (!s || !strcmp(s, "*"))
        return s != NULL;
    int found = 0;
    while (*s) {
        s += strspn(s, " \t");
        if (!strncmp(s, "W/", 2))
            s += 2;
        if (*s != '"')
            return 0;
        const char *end = strchr(s + 1, '"');
        if (!end)
            return 0;
        size_t n = (size_t)(end + 1 - s);
        if (strlen(tag) == n && !memcmp(tag, s, n))
            found = 1;
        s = end + 1;
        s += strspn(s, " \t");
        if (*s && *s++ != ',')
            return 0;
    }
    return found;
}

/* Saturate above the file limit so long decimal fields cannot overflow. */
static int offset_number(const char **p) {
    int n = 0;
    while (**p >= '0' && **p <= '9') {
        if (n <= (int)MAX_FILE)
            n = n * 10 + (**p - '0');
        (*p)++;
    }
    return n;
}

/* 0 = full response, 1 = partial, -1 = unsatisfiable. */
static int byte_range(const char *p, int size, int *first, int *last) {
    if (!p || strncmp(p, "bytes=", 6))
        return 0;
    p += 6;
    int suffix = *p == '-';
    int a = offset_number(&p);
    if (*p != '-')
        return 0;
    p++;
    int open = !*p;
    int b = offset_number(&p);
    if (*p || (suffix && open) || (!suffix && !open && b < a))
        return 0;
    if (!size || (suffix ? !b : a >= size))
        return -1;
    *first = suffix ? (b < size ? size - b : 0) : a;
    *last = suffix || open || b >= size ? size - 1 : b;
    return 1;
}

static void serve_asset(Socket client, int head, const Asset *a, const Conditions *cond) {
    char tag[48], fields[192];
    snprintf(tag, sizeof tag, "\"%016llx-%d\"", a->fingerprint, a->size);
    int n = snprintf(fields, sizeof fields, "ETag: W/%s\r\nAccept-Ranges: bytes\r\n", tag);
    if (matches(cond->validator, tag)) {
        respond(client, head, "304 Not Modified", a->type, NULL, a->size, fields, 1);
        return;
    }
    int first, last;
    int range = head || cond->ignore_range ? 0 : byte_range(cond->range, a->size, &first, &last);
    if (range < 0) {
        snprintf(fields, sizeof fields, "Content-Range: bytes */%d\r\n", a->size);
        error_page(client, 0, a->site, "416 Range Not Satisfiable",
                   "The requested bytes are outside this file.", fields);
    } else if (range) {
        snprintf(fields + n, sizeof fields - n, "Content-Range: bytes %d-%d/%d\r\n",
                 first, last, a->size);
        respond(client, 0, "206 Partial Content", a->type, a->data + first,
                last - first + 1, fields, 1);
    } else
        respond(client, head, "200 OK", a->type, a->data, a->size, fields, 1);
}

static void serve(Socket client, unsigned ip) {
    char input[8192] = {0};
    int head = 0;
    size_t used = 0;
    unsigned long long start = clock_ms();
    while (!strstr(input, "\r\n\r\n")) {
        if (used == sizeof input - 1) {
            error_page(client, head, -1, "431 Request Header Fields Too Large",
                       "Reduce the size of the request headers and try again.", "");
            return;
        }
        int n;
#ifdef TINYC_TLS
        if (session)
            n = tls_io(client, start, input + used, NULL, (int)(sizeof input - 1 - used));
        else
#endif
        {
            if (!remaining(client, SO_RCVTIMEO, start))
                return;
            n = (int)recv(client, input + used, (int)(sizeof input - 1 - used), 0);
        }
        if (n <= 0)
            return;
        head = !strncmp(input, "HEAD ", 5);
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
    if (!strncmp(version, "HTTP/", 5) && strlen(version) == 8 &&
        version[5] >= '2' && version[5] <= '9' && version[6] == '.' &&
        version[7] >= '0' && version[7] <= '9') {
        error_page(client, head, -1, "505 HTTP Version Not Supported",
                   "Use HTTP/1.0 or HTTP/1.1 for this server.", "");
        return;
    }
    if (strcmp(version, "HTTP/1.1") && strcmp(version, "HTTP/1.0"))
        goto bad;
    for (unsigned char *c = (unsigned char *)path; *c; c++)
        if (*c < 33 || *c > 126 || *c == '#')
            goto bad;
    int site;
    Conditions cond = {0};
    if (!parse_headers(end + 2, !strcmp(version, "HTTP/1.1"), &site, &cond))
        goto bad;
    if (!allowed(ip)) {
        error_page(client, head, site, "429 Too Many Requests",
                   "Wait a moment before trying again.", "Retry-After: 1\r\n");
        return;
    }
    if (site < 0) {
        error_page(client, head, -1, "421 Misdirected Request",
                   "This server does not serve that hostname.", "");
        return;
    }
    if (!head && strcmp(input, "GET")) {
        error_page(client, 0, site, "405 Method Not Allowed",
                   "This resource accepts GET and HEAD requests.", "");
        return;
    }
    unsigned long long count = ++requests;
    char *query = strchr(path, '?');
    if (query)
        *query++ = 0;
    if (status_enabled && !strcmp(path, "/api/status")) {
        char json[160];
        int n = snprintf(json, sizeof json,
                         "{\"server\":\"TinyC/" TINYC_VERSION "\",\"requests\":%llu,\"uptime\":%.0f}", count,
                         difftime(time(NULL), started));
        if (n > 0 && n < (int)sizeof json)
            respond(client, head, "200 OK", "application/json", json, n, "", 0);
        else
            goto internal;
        return;
    }
    if (maintenance) {
        char retry[40];
        snprintf(retry, sizeof retry, "Retry-After: %u\r\n", maintenance);
        error_page(client, head, site, "503 Service Unavailable",
                   "This site is undergoing maintenance. Please try again later.", retry);
        return;
    }
    char index[PATH_CAP];
    if (path[strlen(path) - 1] == '/') {
        if (snprintf(index, sizeof index, "%sindex.html", path) >= (int)sizeof index) {
            goto too_long;
            return;
        }
        path = index;
    }
    const Asset *asset = lookup(site, path);
    if (asset) {
        serve_asset(client, head, asset, &cond);
        return;
    }
    /* Only redirect a verified index on this site, never a supplied host. */
    if (path != index && path[1] != '/' &&
        snprintf(index, sizeof index, "%s/index.html", path) < (int)sizeof index &&
        lookup(site, index)) {
        char location[PATH_CAP + 32];
        int n = snprintf(location, sizeof location, "Location: %s/%s%s\r\n",
                         path, query ? "?" : "", query ? query : "");
        if (n < 0 || (size_t)n >= sizeof location)
            goto too_long;
        else
            respond(client, head, "308 Permanent Redirect", "text/plain", "", 0, location, 0);
        return;
    }
    error_page(client, head, site, "404 Not Found", "The requested file was not found.", "");
    return;
too_long:
    error_page(client, head, site, "414 URI Too Long", "Use a shorter address.", "");
    return;
internal:
    error_page(client, head, site, "500 Internal Server Error",
               "The server could not complete your request. Please try again later.", "");
    return;
bad:
    error_page(client, head, -1, "400 Bad Request",
               "The server could not read this request. Check the address and try again.", "");
}
