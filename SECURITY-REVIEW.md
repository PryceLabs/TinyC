# TinyC 1.7 application security review

This is a first-party engineering review of the changes between 1.6 and 1.7. It covers the request parser, FastCGI boundary, example account handler and private worker tests. It does not certify the server, PHP, OpenSSL, public proxy settings, operating system or third-party scripts. No public application was tested.

## Controls checked

| Boundary | Control and evidence |
| --- | --- |
| Configuration | Application routes require native TLS, a configured origin, a fixed script outside the public tree and one explicit root. Startup without TLS was rejected. |
| Request framing | One decimal Content-Length, no transfer coding, no content coding for POST. Header and binary body are separated. POST connections close. The integration suite submits binary data and a 100,000-byte file across multiple records. |
| Request authorization | Exact application routes accept POST. Static and read-only routes reject it. A missing or different Origin is denied. The example verifies a session-bound CSRF token before each action. |
| Session | One allowlisted host-only cookie. Duplicate session IDs are rejected. Tests check the cookie attributes, failed password, rotation after login, old ID invalidation, logout and replay of the expired ID. |
| Upload | Enforce body length before allocating. Buffer a complete bounded body before dispatch. The example rejects NUL-containing text and consumes temporary files without publishing or retaining them. |
| Worker response | No-store, fixed status list, local path-only 303, no arbitrary response headers, no arbitrary cookies. The legacy suite covers unavailable workers, timeouts, output limits and filtering. |
| Resource use | Worker deadline and output cap plus a three-second body read budget. Default 1 MiB body cap per active request. Server request logs omit form data and cookie values. Backend logging needs separate review. |

## Corrections during review

- A rejected form could lose its response when unread TLS records were pending. Added bounded discard after sending the error. A disconnected client or very large submission can still end before delivery.
- PHP can emit a numeric status without a reason phrase. The gateway now recognizes supported numeric responses and supplies its own reason text.
- Removed compiler diagnostics for signed length conversions and shadowed variables. Explicitly cleanse the allocated POST buffer before release. This does not scrub every copy held by the OS, TLS or workers.

## Reproducing the checks

Run from the source tree as an unprivileged Linux user with OpenSSL development files, Python 3, PHP CLI and isolated test workers available.

~~~sh
make test test-tls tinyc-full
build=$(mktemp -d)
cc -std=c11 -O1 -g -Wall -Wextra -Wformat=2 -Wshadow -Wconversion -Werror \
  -fsanitize=address,undefined -fno-omit-frame-pointer -DTINYC_TLS -DTINYC_GATEWAY \
  -pthread server.c -o "$build/tinyc-check" -lssl -lcrypto
export UBSAN_OPTIONS=halt_on_error=1
python3 tests/gateway.py "$build/tinyc-check" "$(command -v php-cgi)" "$(command -v fcgiwrap)"
python3 tests/application.py "$build/tinyc-check" "$(command -v php-cgi)" "$(command -v fcgiwrap)"
~~~

Use a private build directory on shared machines. The application test also accepts a php-fpm executable in place of php-cgi. Tested on Linux using PHP 8.5 CGI, an isolated PHP-FPM 8.5 pool and fcgiwrap. AddressSanitizer and UndefinedBehaviorSanitizer reported no findings in these runs. No high-load, independent penetration or third-party code audit was performed.

## Remaining deployment responsibilities

- Treat every application, static asset and script sharing the origin as trusted. Host cookies cross ports. Separate unrelated apps by hostname, process and worker identity. Do not share writable script directories.
- The sample has one account and no account-specific throttling, MFA, recovery or registration. Configure login attempt controls and monitoring in your identity layer. Keep state-changing actions out of GET and HEAD handlers.
- Enforce quotas, ownership, permission checks and cleanup on the private session and upload volumes. PHP and CGI workers can consume memory, storage and CPU outside TinyC's limits. Use independent OS restrictions and worker timeouts.
- The example accepts temporary UTF-8 text only. Persisting files, scanning documents and authorizing downloads are separate application responsibilities. Never trust supplied filenames or extensions.
- Maintain your TLS credentials and dependencies. Review any proxy or TLS termination changes separately. The static documentation service does not expose these routes.
