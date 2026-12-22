/* Only included in tinyc-full. One origin and session namespace per process. */
#define SID_NAME "__Host-TinyC"
#define SID_PREFIX SID_NAME "="
static const char *app_origin;
static unsigned app_count, body_limit = 1048576;

typedef struct {
    const char *origin, *type;
    char *cookies;
    unsigned length;
    int post, declared, host_ok;
    const unsigned char *buffer;
    size_t buffered;
    char cookie[160];
    unsigned char *body;
} AppRequest;

static int set_origin(const char *value) {
    if (strncmp(value, "https://", 8) || strlen(value) > 267) return 0;
    char name[268];
    strcpy(name, value + 8);
    char *port_text = strchr(name, ':');
    if (port_text) {
        *port_text++ = 0;
        if (!*port_text || strlen(port_text) > 5 || port_text[strspn(port_text, "0123456789")] ||
            *port_text == '0' || atoi(port_text) > 65535) return 0;
    }
    if (!valid_host(name)) return 0;
    app_origin = value;
    return 1;
}

static int valid_id(const char *value) {
    size_t n = strlen(value);
    return n >= 22 && n <= 128 &&
           n == strspn(value, "0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ,-_");
}

/* Do not expose unrelated cookies, authorization or proxy headers to scripts. */
static int session_input(AppRequest *a) {
    char *p = a->cookies;
    while (p && *p) {
        p += strspn(p, " \t");
        char *next = strchr(p, ';');
        if (next) *next++ = 0;
        if (!strncmp(p, SID_PREFIX, sizeof SID_PREFIX - 1)) {
            if (*a->cookie || !valid_id(p + sizeof SID_PREFIX - 1)) return 0;
            strcpy(a->cookie, p);
        }
        p = next;
    }
    return 1;
}

static int session_output(char *value, char *dst, size_t size) {
    if (strncmp(value, SID_PREFIX, sizeof SID_PREFIX - 1)) return 0;
    char *id = value + sizeof SID_PREFIX - 1;
    id[strcspn(id, ";")] = 0;
    int clear = !*id || !strcmp(id, "deleted");
    if (!clear && !valid_id(id)) return 0;
    int n = snprintf(dst, size, "Set-Cookie: " SID_PREFIX "%s; Path=/; Secure; HttpOnly; SameSite=Strict%s\r\n",
                     clear ? "" : id, clear ? "; Max-Age=0" : "");
    return n > 0 && (size_t)n < size;
}

static int form_type(const char *type) {
    if (!type) return 0;
    if (!ci_cmp(type, "application/x-www-form-urlencoded") ||
        !ci_cmp(type, "application/x-www-form-urlencoded; charset=UTF-8")) return 1;
    const char prefix[] = "multipart/form-data; boundary=";
    if (strncasecmp(type, prefix, sizeof prefix - 1)) return 0;
    const char *boundary = type + sizeof prefix - 1;
    size_t n = strlen(boundary);
    return n && n <= 70 && n == strspn(boundary,
        "0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ'()+_,-./:=?");
}

/* Read the complete bounded body before dispatch. POST closes the connection. */
static int prepare_application(Socket client, int head, AppRequest *a) {
    if (!session || !a->host_ok || (a->post && (!a->origin || ci_cmp(a->origin, app_origin)))) {
        error_page(client, head, 0, "403 Forbidden", "This origin is not permitted.", "");
        return 0;
    }
    if (!session_input(a)) {
        error_page(client, head, 0, "400 Bad Request", "Invalid session cookie.", "");
        return 0;
    }
    if (!a->post) return 1;
    if (!a->declared) {
        error_page(client, 0, 0, "411 Length Required", "Specify the form length.", "");
        return 0;
    }
    if (a->length > body_limit) {
        error_page(client, 0, 0, "413 Content Too Large", "The form exceeds the size limit.", "");
        return 0;
    }
    if (!form_type(a->type)) {
        error_page(client, 0, 0, "415 Unsupported Media Type", "Use a supported form encoding.", "");
        return 0;
    }
    if (a->buffered > a->length) {
        error_page(client, 0, 0, "400 Bad Request", "Unexpected request data.", "");
        return 0;
    }
    if (!a->length) return 1;
    a->body = malloc(a->length);
    if (!a->body) {
        error_page(client, 0, 0, "503 Service Unavailable", "Please retry later.", "");
        return 0;
    }
    memcpy(a->body, a->buffer, a->buffered);
    unsigned long long start = clock_ms();
    for (size_t offset = a->buffered; offset < a->length;) {
        int n = tls_io(client, start, (char *)a->body + offset, NULL, (int)(a->length - offset));
        if (n <= 0) {
            OPENSSL_cleanse(a->body, a->length);
            free(a->body);
            a->body = NULL;
            error_page(client, 0, 0, "408 Request Timeout", "Incomplete form body.", "");
            return 0;
        }
        offset += (size_t)n;
    }
    return 1;
}
