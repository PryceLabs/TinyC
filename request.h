/* Bounded HTTP/1.x requests. Only explicit application routes accept bodies. */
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
    int ignore_range, close, encoding_seen;
    char *encoding;
#ifdef TINYC_GATEWAY
    AppRequest app;
#endif
} Conditions;

static int parse_headers(char *line, int http11, int *site, Conditions *cond) {
    char *request_host = NULL;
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
            if (request_host)
                return 0;
            request_host = value;
#ifdef TINYC_GATEWAY
            cond->app.host_ok = app_origin && !ci_cmp(value, app_origin + 8);
#endif
            char *request_port = strchr(request_host, ':');
            if (request_port) {
                *request_port++ = 0;
                if (!*request_port || strlen(request_port) > 5 || request_port[strspn(request_port, "0123456789")] || !atoi(request_port) ||
                    atoi(request_port) > 65535)
                    return 0;
            }
            if (!valid_host(request_host))
                return 0;
        } else if (!ci_cmp(line, "Connection")) {
            if (ci_cmp(value, "keep-alive"))
                cond->close = 1;
        } else if (!ci_cmp(line, "Accept-Encoding")) {
            cond->encoding = cond->encoding_seen++ ? NULL : value;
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
        else if (!ci_cmp(line, "Content-Length")) {
            if (length_seen++) return 0;
#ifdef TINYC_GATEWAY
            if (cond->app.post) {
                if (!number(value, 2147483647u, &cond->app.length)) return 0;
                cond->app.declared = 1;
            } else
#endif
            if (strcmp(value, "0")) return 0;
        }
#ifdef TINYC_GATEWAY
        else if (!ci_cmp(line, "Origin")) {
            if (cond->app.origin) return 0;
            cond->app.origin = value;
        } else if (!ci_cmp(line, "Content-Type")) {
            if (cond->app.type) return 0;
            cond->app.type = value;
        } else if (!ci_cmp(line, "Cookie")) {
            if (cond->app.cookies) return 0;
            cond->app.cookies = value;
        } else if (!ci_cmp(line, "Content-Encoding")) {
            if (cond->app.post) return 0;
        }
#endif
        line = end + 2;
    }
    if (line[1] != '\n' || (!request_host && (http11 || sites[0].name)))
        return 0;
    *site = -1;
    for (int i = 0; i < site_count; i++) {
        if (!sites[i].name || !ci_cmp(request_host, sites[i].name)) {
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

static int quality(char *q) {
    if (!q)
        return 1000;
    q += strspn(q, " \t");
    if ((*q != 'q' && *q != 'Q') || q[1] != '=' || (q[2] != '0' && q[2] != '1'))
        return 0;
    int n = q[2] == '1' ? 1000 : 0;
    q += 3;
    if (*q == '.') {
        q++;
        for (int scale = 100; scale && *q >= '0' && *q <= '9'; scale /= 10)
            n += (*q++ - '0') * scale;
    }
    return q[strspn(q, " \t")] || n > 1000 ? 0 : n;
}

static const Asset *variant(const Asset *a, char *list, const char **encoding) {
    int br = -1, gzip = -1, plain = -1, wildcard = -1;
    while (list && *list) {
        char *token = list + strspn(list, " \t");
        list = strchr(token, ',');
        if (list)
            *list++ = 0;
        char *q = strchr(token, ';');
        if (q)
            *q++ = 0;
        char *end = token + strlen(token);
        while (end > token && (end[-1] == ' ' || end[-1] == '\t'))
            *--end = 0;
        if (!ci_cmp(token, "br")) br = quality(q);
        if (!ci_cmp(token, "gzip")) gzip = quality(q);
        if (!ci_cmp(token, "identity")) plain = quality(q);
        if (!strcmp(token, "*")) wildcard = quality(q);
    }
    if (plain < 0 && wildcard == 0)
        plain = 0;
    int best = plain;
    const Asset *chosen = plain ? a : NULL;
    for (int i = 0; i < 2; i++) {
        int score = i ? gzip : br;
        if (score < 0) score = wildcard;
        if (score <= 0 || score < best || (score == best && chosen != a))
            continue;
        char path[PATH_CAP];
        if (snprintf(path, sizeof path, "%s.%s", a->url, i ? "gz" : "br") >= (int)sizeof path)
            continue;
        const Asset *v = lookup(a->site, path);
        if (v) {
            chosen = v;
            best = score;
            *encoding = i ? "Content-Encoding: gzip\r\n" : "Content-Encoding: br\r\n";
        }
    }
    return chosen;
}

static void serve_asset(Socket client, int head, const Asset *a, const Conditions *cond) {
    const char *type = a->type, *encoding = "";
    if (precompressed && cond->encoding) {
        const Asset *v = variant(a, cond->encoding, &encoding);
        if (!v) {
            error_page(client, head, a->site, "406 Not Acceptable",
                       "No acceptable encoding is available.", "Vary: Accept-Encoding\r\n");
            return;
        }
        a = v;
    }
    char tag[48], fields[192];
    snprintf(tag, sizeof tag, "\"%016llx-%d\"", a->fingerprint, a->size);
    int n = snprintf(fields, sizeof fields, "ETag: W/%s\r\nAccept-Ranges: bytes\r\n%s%s", tag,
                     precompressed ? "Vary: Accept-Encoding\r\n" : "", encoding);
    if (matches(cond->validator, tag)) {
        respond(client, head, "304 Not Modified", type, NULL, a->size, fields, 1);
        return;
    }
    int first, last;
    int range = head || cond->ignore_range ? 0 : byte_range(cond->range, a->size, &first, &last);
    if (range < 0) {
        snprintf(fields, sizeof fields, "Content-Range: bytes */%d\r\n", a->size);
        error_page(client, 0, a->site, "416 Range Not Satisfiable",
                   "The requested bytes are outside this file.", fields);
    } else if (range) {
        snprintf(fields + n, sizeof fields - (size_t)n, "Content-Range: bytes %d-%d/%d\r\n",
                 first, last, a->size);
        respond(client, 0, "206 Partial Content", type, a->data + first,
                last - first + 1, fields, 1);
    } else
        respond(client, head, "200 OK", type, a->data, a->size, fields, 1);
}

static void process_request(Socket client, unsigned ip, char *input, int head, int more, size_t consumed, size_t buffered) {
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
    int post = 0;
#ifdef TINYC_GATEWAY
    post = cond.app.post = !strcmp(input, "POST");
    cond.app.buffer = (unsigned char *)input + consumed;
    cond.app.buffered = buffered;
#else
    (void)consumed;
    (void)buffered;
#endif
    if (!parse_headers(end + 2, !strcmp(version, "HTTP/1.1"), &site, &cond))
        goto bad;
    if (!permitted(ip)) {
        error_page(client, head, -1, "403 Forbidden", "Access denied.", "");
        return;
    }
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
    if (!post && !head && strcmp(input, "GET")) {
        error_page(client, 0, site, "405 Method Not Allowed",
                   "This resource accepts GET and HEAD requests.", "");
        return;
    }
    reuse = !post && more && !cond.close && !strcmp(version, "HTTP/1.1");
    unsigned long long count = ++requests;
    char *query = strchr(path, '?');
    if (query)
        *query++ = 0;
    if (!post && status_enabled && !strcmp(path, "/api/status")) {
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
    for (unsigned i = 0; i < rewrite_count; i++)
        if (!strcmp(path, rewrites[i].from)) {
            path = (char *)rewrites[i].to;
            break;
        }
#ifdef TINYC_GATEWAY
    if (gateway_request(client, head, path, query, &cond.app))
        return;
#endif
    if (post) {
        error_page(client, 0, site, "405 Method Not Allowed", "POST is disabled here.", "");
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
    if (asset && strcmp(asset->type, "sidecar")) {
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

static void serve(Socket client, unsigned ip) {
    char input[8192] = {0};
    size_t used = 0;
    for (unsigned request = 0; request < keepalive; request++) {
        if (used && !strstr(input, "\r\n\r\n") && memchr(input, 0, used)) return;
        unsigned long long begin = clock_ms();
        unsigned long long start = begin;
        response_code = 0;
        reuse = app_response = 0;
        char *end;
        while (!(end = strstr(input, "\r\n\r\n"))) {
            if (used == sizeof input - 1) {
                error_page(client, !strncmp(input, "HEAD ", 5), -1,
                           "431 Request Header Fields Too Large", "Reduce the request headers.", "");
                return;
            }
            int n;
            unsigned long long deadline = request && !used ? start - (3000 - idle_ms) : start;
#ifdef TINYC_TLS
            if (session)
                n = tls_io(client, deadline, input + used, NULL, (int)(sizeof input - 1 - used));
            else
#endif
            {
                if (!remaining(client, SO_RCVTIMEO, deadline))
                    return;
#ifdef _WIN32
                n = recv(client, input + used, (int)(sizeof input - 1 - used), 0);
#else
                n = (int)recv(client, input + used, sizeof input - 1 - used, 0);
#endif
            }
            if (n <= 0)
                return;
            used += (size_t)n;
            input[used] = 0;
            if (!strstr(input, "\r\n\r\n") && memchr(input, 0, used)) {
                error_page(client, !strncmp(input, "HEAD ", 5), -1, "400 Bad Request",
                           "Invalid request.", "");
                return;
            }
        }
        size_t consumed = (size_t)(end - input) + 4;
#ifdef TINYC_GATEWAY
        int submitting = session && !strncmp(input, "POST ", 5);
#endif
        process_request(client, ip, input, !strncmp(input, "HEAD ", 5), request + 1 < keepalive, consumed, used - consumed);
#ifdef TINYC_GATEWAY
        /* Give a rejected submission time to receive the error before TCP close.
         * Discard at most 256 KiB for 100 ms, without forwarding or reusing it. */
        if (submitting && response_code >= 400) {
            unsigned long long drain_start = clock_ms() - 2900;
            for (unsigned i = 0; i < 32; i++)
                if (tls_io(client, drain_start, input, NULL, sizeof input) <= 0)
                    break;
        }
#endif
        if (log_level == 2 || (log_level == 1 && (!response_code || response_code >= 400)))
            fprintf(stderr, "time=%lld status=%u duration_ms=%llu\n", (long long)time(NULL),
                    response_code, clock_ms() - begin);
#ifndef _WIN32
        if (draining)
            return;
#endif
        if (!reuse)
            return;
        used -= consumed;
        memmove(input, input + consumed, used);
        input[used] = 0;
    }
}
