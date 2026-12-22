/* Options are parsed before startup. Config strings live for the entire process. */
static const char *host = "127.0.0.1", *root;
static unsigned long port = 8787;
static unsigned rate, burst, maintenance;
static int log_level, check_only;
static unsigned seen;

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
                                 "maintenance",
#ifdef TINYC_TLS
                                 "tls-cert", "tls-key",
#endif
    };
    unsigned i = 0;
    while (i < sizeof keys / sizeof keys[0] && strcmp(key, keys[i]))
        i++;
    if (!value || !*value || i >= sizeof keys / sizeof keys[0])
        return 0;
    if ((seen & (1u << i)) && strcmp(key, "site"))
        return 0;
    seen |= 1u << i;
#ifdef TINYC_TLS
    if (!strcmp(key, "tls-cert")) {
        cert_path = value;
        return 1;
    }
    if (!strcmp(key, "tls-key")) {
        key_path = value;
        return 1;
    }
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
            char *dir = !strcmp(line, "site") ? split_word(value) : NULL;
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
        const char *dir = !strcmp(key, "site") && i + 1 < argc ? argv[++i] : NULL;
        if (!option(key, value, dir))
            return 0;
    }
    if (config && !read_config(config))
        return 0;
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
