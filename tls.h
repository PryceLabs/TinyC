/* Optional Linux transport. The shared context is immutable after startup. */
#include <poll.h>
#include <openssl/ssl.h>
#include <openssl/err.h>

static const char *cert_path, *key_path;
static unsigned handshake_ms = 3000, hsts_seconds;
static int tls_min = TLS1_2_VERSION;
static char hsts_header[80];
static SSL_CTX *tls_context;
static _Thread_local SSL *session;
static _Thread_local int established;

static int no_prompt(char *buf, int size, int writing, void *arg) {
    (void)buf; (void)size; (void)writing; (void)arg;
    return 0;
}

static int tls_init(void) {
    if (!cert_path || !key_path) {
        fprintf(stderr, "TLS requires both tls-cert and tls-key\n");
        return 0;
    }
    if (hsts_seconds)
        snprintf(hsts_header, sizeof hsts_header, "Strict-Transport-Security: max-age=%u\r\n",
                 hsts_seconds);
    tls_context = SSL_CTX_new(TLS_server_method());
    if (!tls_context)
        return 0;
    SSL_CTX_set_default_passwd_cb(tls_context, no_prompt);
    SSL_CTX_set_options(tls_context, SSL_OP_NO_RENEGOTIATION | SSL_OP_NO_COMPRESSION);
    SSL_CTX_set_session_cache_mode(tls_context, SSL_SESS_CACHE_OFF);
    if (!SSL_CTX_set_min_proto_version(tls_context, tls_min) ||
        SSL_CTX_use_certificate_chain_file(tls_context, cert_path) != 1 ||
        SSL_CTX_use_PrivateKey_file(tls_context, key_path, SSL_FILETYPE_PEM) != 1 ||
        SSL_CTX_check_private_key(tls_context) != 1) {
        fprintf(stderr, "Cannot initialize TLS. Check certificate chain and private key.\n");
        ERR_print_errors_fp(stderr);
        return 0;
    }
    return 1;
}

/* Retry the same operation under one deadline, including partial TLS records. */
static int tls_io(Socket fd, unsigned long long start, char *in, const char *out, int len) {
    unsigned budget = in || out ? 3000 : handshake_ms;
    for (;;) {
        if (clock_ms() - start >= budget)
            return -1;
        ERR_clear_error();
        int n = in ? SSL_read(session, in, len) :
                out ? SSL_write(session, out, len) : SSL_accept(session);
        if (n > 0)
            return n;
        int error = SSL_get_error(session, n);
        if (error != SSL_ERROR_WANT_READ && error != SSL_ERROR_WANT_WRITE) {
            established = 0;
            return -1;
        }
        struct pollfd p = {fd, error == SSL_ERROR_WANT_READ ? POLLIN : POLLOUT, 0};
        unsigned long long elapsed = clock_ms() - start;
        if (elapsed >= budget || poll(&p, 1, (int)budget - (int)elapsed) <= 0)
            return -1;
    }
}

static int tls_open(Socket fd, unsigned long long start) {
    int flags = fcntl(fd, F_GETFL);
    if (flags == -1 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) == -1)
        return 0;
    session = SSL_new(tls_context);
    established = session && SSL_set_fd(session, fd) == 1 &&
                  tls_io(fd, start, NULL, NULL, 0) == 1;
    return established;
}

static void tls_close(void) {
    if (established)
        SSL_shutdown(session);
    SSL_free(session);
    session = NULL;
    established = 0;
}
