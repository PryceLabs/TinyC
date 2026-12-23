/* Options are parsed before startup. Config strings live for the entire process. */
static const char *host = "127.0.0.1", *root;
static unsigned long port = 8787;
static unsigned rate, burst, maintenance;
static int log_level, check_only;
static unsigned seen;
#ifdef TINYC_TLS
static int tls_policy;
#endif
static unsigned keepalive = 1, idle_ms = 1000;
typedef struct { const char *from, *to; } Rule;
static Rule rewrites[32];
static unsigned rewrite_count;
typedef struct { unsigned network, mask; int deny; } Network;
static Network networks[32];
static unsigned network_count, have_allow;

static int add_network(const char *s, int deny) {
    if (!s || network_count == 32)
        return 0;
    unsigned ip = 0, prefix = 0;
    for (int i = 0; i < 4; i++) {
        size_t n = strspn(s, "0123456789");
        if (!n || n > 3 || (n > 1 && *s == '0') || s[n] != (i == 3 ? '/' : '.'))
            return 0;
        unsigned octet = (unsigned)atoi(s);
        if (octet > 255)
            return 0;
        ip = (ip << 8) | octet;
        s += n + 1;
    }
    if (!*s || strlen(s) > 2 || s[strspn(s, "0123456789")])
        return 0;
    prefix = (unsigned)atoi(s);
    if (prefix > 32)
        return 0;
    unsigned mask = prefix ? ~0u << (32 - prefix) : 0;
    if (ip & ~mask)
        return 0;
    networks[network_count++] = (Network){ip, mask, deny};
    have_allow |= !deny;
    return 1;
}

static int permitted(unsigned ip) {
    int match = !have_allow;
    for (unsigned i = 0; i < network_count; i++) {
        if ((ip & networks[i].mask) == networks[i].network) {
            if (networks[i].deny)
                return 0;
            match = 1;
        }
    }
    return match;
}
static int route_path(const char *s) {
    return s && *s == '/' && strlen(s) < PATH_CAP && !strstr(s, "//") &&
           !strstr(s, "/.") && !s[strspn(s, "/abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_.~")];
}
#ifdef TINYC_GATEWAY
static int number(const char *, unsigned, unsigned *);
#include "gateway.h"
#endif

static int number(const char *s, unsigned max, unsigned *out) {
    if (!*s || s[strspn(s, "0123456789")])
        return 0;
    unsigned long n = strtoul(s, NULL, 10);
    if (n > max)
        return 0;
    *out = (unsigned)n;
    return 1;
}

static int option(const char *key, const char *value, const char *directory) {
    static const char *keys[] = {"bind", "port", "root", "rate", "burst", "log", "status", "site",
                                 "maintenance", "keepalive", "idle-ms", "precompressed", "hide-server",
#ifdef TINYC_GATEWAY
                                 "gateway-timeout", "gateway-limit", "app-origin", "body-limit",
#endif
#ifdef TINYC_TLS
                                 "tls-cert", "tls-key", "tls-min", "hsts", "handshake-ms",
#endif
    };
    if (!strcmp(key, "allow") || !strcmp(key, "deny"))
        return add_network(value, !strcmp(key, "deny"));
    if (!strcmp(key, "rewrite")) {
        if (!route_path(value) || !route_path(directory) || rewrite_count >= 32)
            return 0;
        for (unsigned j = 0; j < rewrite_count; j++)
            if (!strcmp(value, rewrites[j].from))
                return 0;
        rewrites[rewrite_count++] = (Rule){value, directory};
        return 1;
    }
    unsigned i = 0;
    while (i < sizeof keys / sizeof keys[0] && strcmp(key, keys[i]))
        i++;
    if (!value || !*value || i >= sizeof keys / sizeof keys[0])
        return 0;
    if ((seen & (1u << i)) && strcmp(key, "site"))
        return 0;
    seen |= 1u << i;
#ifdef TINYC_TLS
    if (!strcmp(key, "handshake-ms") || !strcmp(key, "hsts") || !strcmp(key, "tls-min"))
        tls_policy = 1;
    if (!strcmp(key, "handshake-ms"))
        return number(value, 10000, &handshake_ms) && handshake_ms >= 100;
    if (!strcmp(key, "hsts"))
        return number(value, 31536000, &hsts_seconds);
    if (!strcmp(key, "tls-min")) {
        if (!strcmp(value, "1.3")) tls_min = TLS1_3_VERSION;
        else if (strcmp(value, "1.2")) return 0;
        return 1;
    }
    if (!strcmp(key, "tls-cert")) {
        cert_path = value;
        return 1;
    }
    if (!strcmp(key, "tls-key")) {
        key_path = value;
        return 1;
    }
#endif
    if (!strcmp(key, "keepalive"))
        return number(value, 100, &keepalive) && keepalive;
    if (!strcmp(key, "idle-ms"))
        return number(value, 3000, &idle_ms) && idle_ms >= 100;
    if (!strcmp(key, "precompressed") || !strcmp(key, "hide-server")) {
        if (strcmp(value, "on") && strcmp(value, "off"))
            return 0;
        int *setting = !strcmp(key, "precompressed") ? &precompressed : &hide_server;
        *setting = !strcmp(value, "on");
        return 1;
    }
#ifdef TINYC_GATEWAY
    if (!strcmp(key, "app-origin"))
        return set_origin(value);
    if (!strcmp(key, "body-limit"))
        return number(value, 4194304, &body_limit) && body_limit;
    if (!strcmp(key, "gateway-timeout"))
        return number(value, 10000, &gateway_timeout) && gateway_timeout >= 100;
    if (!strcmp(key, "gateway-limit"))
        return number(value, 1048576, &gateway_limit) && gateway_limit >= 1024;
#endif
    if (!strcmp(key, "bind"))
        host = value;
    else if (!strcmp(key, "port")) {
        unsigned n;
        if (!number(value, 65535, &n) || !n)
            return 0;
        port = n;
    } else if (!strcmp(key, "root")) {
        if (site_count)
            return 0;
        root = value;
    } else if (!strcmp(key, "site")) {
        if (root || site_count >= MAX_SITES || !valid_host(value) || !directory || !*directory)
            return 0;
        for (int j = 0; j < site_count; j++)
            if (!ci_cmp(value, sites[j].name))
                return 0;
        sites[site_count++] = (Site){value, directory};
    } else if (!strcmp(key, "rate"))
        return number(value, 100000, &rate);
    else if (!strcmp(key, "burst"))
        return number(value, 100000, &burst) && burst;
    else if (!strcmp(key, "log")) {
        if (!strcmp(value, "all"))
            log_level = 2;
        else if (!strcmp(value, "errors"))
            log_level = 1;
        else if (strcmp(value, "off"))
            return 0;
    } else if (!strcmp(key, "maintenance")) {
        return number(value, 86400, &maintenance);
    } else if (!strcmp(key, "status")) {
        if (!strcmp(value, "on"))
            status_enabled = 1;
        else if (strcmp(value, "off"))
            return 0;
    }
    return 1;
}

static char *split_word(char *line) {
    char *end = line + strcspn(line, " \t");
    if (*end)
        *end++ = 0;
    return end + strspn(end, " \t");
}
static int read_config(const char *path) {
    static char buf[32769];
    FILE *file = fopen(path, "rb");
    if (!file) {
        perror(path);
        return 0;
    }
    size_t n = fread(buf, 1, sizeof buf, file);
    int invalid = ferror(file) || n == sizeof buf || memchr(buf, 0, n) != NULL;
    fclose(file);
    if (invalid) {
        fprintf(stderr, "Invalid or oversized configuration\n");
        return 0;
    }
    char *line = buf;
    for (unsigned row = 1; *line; row++) {
        char *next = line + strcspn(line, "\n");
        if (*next)
            *next++ = 0;
        line += strspn(line, " \t");
        char *tail = line + strlen(line);
        while (tail > line && strchr(" \t\r", tail[-1]))
            *--tail = 0;
        if (*line && *line != '#') {
            char *value = split_word(line);
#ifdef TINYC_GATEWAY
            if (!strcmp(line, "gateway") || !strcmp(line, "application")) {
                if (!add_gateway(value, !strcmp(line, "application")))
                    return 0;
                line = next;
                continue;
            }
#endif
            char *dir = (!strcmp(line, "site") || !strcmp(line, "rewrite")) ? split_word(value) : NULL;
            if (!option(line, value, dir)) {
                fprintf(stderr, "%s:%u: invalid or repeated directive\n", path, row);
                return 0;
            }
        }
        line = next;
    }
    if (!root && !site_count) {
        fprintf(stderr, "Specify root or site in the configuration\n");
        return 0;
    }
    return 1;
}

static int configure(int argc, char **argv) {
    const char *config = NULL;
    for (int i = 1; i < argc; i++) {
        const char *arg = argv[i];
        if (!strcmp(arg, "--check")) {
            check_only = 1;
            continue;
        }
        if (!strcmp(arg, "--config") && !seen && !config && i + 1 < argc) {
            config = argv[++i];
            continue;
        }
        if (config || strncmp(arg, "--", 2))
            return 0;
        const char *key = arg + 2;
        const char *value = !strcmp(key, "status") ? "on" : (i + 1 < argc ? argv[++i] : NULL);
        const char *dir = (!strcmp(key, "site") || !strcmp(key, "rewrite")) && i + 1 < argc ? argv[++i] : NULL;
        if (!option(key, value, dir))
            return 0;
    }
    if (config && !read_config(config))
        return 0;
#ifdef TINYC_GATEWAY
    if (app_count && (!app_origin || !cert_path || !key_path)) {
        fprintf(stderr, "Application routes require app-origin and native TLS\n");
        return 0;
    }
    if (gateway_count && (site_count || !root || !validate_gateways(root))) {
        fprintf(stderr, "Gateway routes require one root and separate trusted script files\n");
        return 0;
    }
#endif
#ifdef TINYC_TLS
    if (!cert_path && tls_policy)
        return 0;
#endif
    if (!rate && burst) {
        fprintf(stderr, "burst requires a positive rate\n");
        return 0;
    }
    if (rate && !burst)
        burst = rate;
    if (!site_count) {
        if (!root && !strncmp(host, "127.", 4))
            status_enabled = 1;
        sites[site_count++] = (Site){NULL, root ? root : "public"};
    } else if (status_enabled) {
        fprintf(stderr, "Status unavailable in named-site mode\n");
        return 0;
    }
    return 1;
}
