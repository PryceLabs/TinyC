# TinyC

A standalone HTTP server written in C. One executable listens on an IPv4 socket, serves the demo from memory and reports process statistics. No separate web server or runtime is required.

## Quick start with Docker

Choose **stable** for a released build, **nightly** for the latest tested main build, or **1.8.0** to pin this release. Images target Linux AMD64. Docker Desktop users should select Linux containers.

~~~sh
docker pull ghcr.io/prycelabs/tinyc:stable
docker run --rm --name tinyc --read-only --cap-drop=ALL --security-opt=no-new-privileges --memory=64m -p 127.0.0.1:8786:8080 ghcr.io/prycelabs/tinyc:stable
~~~

Visit [the demo](http://127.0.0.1:8786/). For a side-by-side preview, run this in a second terminal and open [nightly](http://127.0.0.1:8787/).

~~~sh
docker run --pull=always --rm --name tinyc-dev --read-only --cap-drop=ALL -p 127.0.0.1:8787:8080 ghcr.io/prycelabs/tinyc:nightly
~~~

To serve your own site, stop the demo and replace its public directory with a read-only mount. Run from the parent of a dedicated site folder containing index.html. Give UID 10001 read access and directory traversal permission.

~~~sh
docker run --rm --read-only --cap-drop=ALL -p 127.0.0.1:8786:8080 --mount "type=bind,src=$PWD/site,dst=/srv/tinyc/public,readonly" ghcr.io/prycelabs/tinyc:stable
~~~

The default Docker command enables /api/status. It returns server version, request count and uptime in seconds. Health checks count as requests. To disable the endpoint, add --no-healthcheck before the image name and append `tinyc --bind 0.0.0.0 --port 8080 --root public --log errors` after it. For virtual hosts, also mount each site directory and replace --root with --site options.

### Operations and troubleshooting

| Symptom or task | Check |
| --- | --- |
| Confirm the exact version | `docker exec tinyc tinyc --version` |
| Updated files still look old | Restart the container to rebuild its in-memory file index |
| New image available | Pull again and recreate the container. Restarting alone keeps the old image |
| Missing file (404) | Check the extension, case, permissions, trailing slash and mount path |
| Wrong host (421) | Use a Host header matching a configured site |
| Too many requests (429) | Wait for tokens to refill and check shared proxy budgets |
| Unhealthy container | Inspect `docker logs tinyc` and check that PORT and /api/status match the running command |

[Native builds](#linux) · [Virtual hosts](#virtual-hosts) · [Configuration](#configuration-and-operations) · [Limits](#limits-and-security) · [Offline Docker release](#stable-docker-release)

## Linux

From the project directory, build with a C11 compiler and POSIX threads.

~~~sh
make
./tinyc
~~~

Or build directly with `cc -std=c11 -O2 -pthread server.c -o tinyc`.

## Windows

With LLVM and the Visual Studio C++ build tools installed, run in PowerShell.

~~~powershell
clang -std=c11 -O2 server.c -lws2_32 -o tinyc.exe
.\tinyc.exe
~~~

## Serve a website

Run `./tinyc` from the repository root for the [built-in demo](http://127.0.0.1:8787/). Press Ctrl+C to stop. For your own site, put only publishable files in a dedicated directory. Check the configuration before starting.

~~~sh
./tinyc --check --root ./my-site
./tinyc --root ./my-site --port 8080
~~~

For example, `my-site/docs/index.html` is available at `http://127.0.0.1:8080/docs/`. A request for /docs redirects to /docs/ when that site contains docs/index.html. TinyC preserves the query string and never lists the directory. A root-level `404.html` provides a custom error page. TinyC never generates a directory listing.

### Virtual hosts

Use a separate directory for each hostname. Test locally without changing DNS.

~~~sh
./tinyc --site blog.test ./blog --site docs.test ./docs
# In another terminal
curl -H 'Host: blog.test' http://127.0.0.1:8787/
curl -H 'Host: docs.test' http://127.0.0.1:8787/
~~~

Named sites require an exact case-insensitive hostname match. Unknown hosts receive HTTP 421. The optional port in the Host header does not affect routing. All sites share one process and are intended for one trusted administrator.

| Option | Behavior |
| --- | --- |
| `--bind IPv4` | Defaults to 127.0.0.1, local clients only |
| `--port PORT` | Defaults to 8787, valid range 1 to 65535 |
| `--root DIR` | One public directory, accepts any valid Host |
| `--site HOST DIR` | Repeat up to 16 times. Cannot combine with --root |
| `--status` | Enable /api/status for a single site. Enabled automatically for the default loopback demo only |
| `--check` | Load content and validate options without opening a listening port |
| `--help` | Print usage and exit |
| `--version` | Print the server version and exit |

## Configuration and operations

Copy `tinyc.conf.example` to `tinyc.conf`, edit the copy, then validate it before starting.

~~~sh
./tinyc --config tinyc.conf --check
./tinyc --config tinyc.conf
~~~

Use either a configuration file or command-line settings. Only `--check` can accompany `--config`. Restart after changes. The plain-text file is limited to 32 KiB. Use one directive per line. Blank lines and lines starting with `#` are ignored. Relative paths start at the working directory. Directory paths may include spaces, without quotes. Specify one `root` or one or more `site` lines. Repeat site, allow, deny, rewrite, application and gateway as documented. Other directives may appear once.

~~~text
bind 127.0.0.1
port 8787
site blog.test ./blog
site docs.test ./docs
log errors
rate 20
burst 60
~~~

For a single site replace both site lines with `root public`. The status endpoint is disabled for configured sites unless you set `status on` in single-site mode.

### Request limits

Use `rate` and `burst` in the file or `--rate 20 --burst 60` on the command line. The example starts each client with 60 requests and restores 20 per second up to that maximum. Each parsed request spends one token. Excess requests receive HTTP 429 with a one-second Retry-After header. By default limiting is off. Rate accepts 0 to 100000. Burst requires a positive rate, accepts 1 to 100000 and defaults to the rate.

The process shares 1,024 IPv4 client slots across all sites. Fully replenished slots can be reused. New clients receive 429 when no slot is available. Addresses come from the TCP connection and stay in memory. Forwarded headers are ignored, so clients behind one proxy or NAT share a budget. This limits requests after header parsing and does not prevent connection floods.

### Logging

Use `log off` (default), `log errors` or `log all`, or the equivalent `--log` option. Request logs go to standard error. Each line contains Unix time, the selected response status and elapsed milliseconds. A zero status means no response was selected. These records do not confirm delivery. Request URLs, headers, cookies and client IP addresses are omitted. Startup errors are still reported when logging is off.

## Choosing a build

| Build | Features | Requirements |
| --- | --- | --- |
| make tinyc | Static files, precompressed assets, rewrites, access rules, keep-alive | C11 and threads |
| make tinyc-tls | Static features and optional native HTTPS | Linux and OpenSSL 3 headers |
| make tinyc-full | Static features, optional HTTPS and local FastCGI | Linux and OpenSSL 3 headers |
| Published Docker images | Standard static HTTP build | Linux AMD64 |

Use the [configuration examples](https://github.com/PryceLabs/TinyC/tree/main/examples) as starting points. Always run the chosen binary with --config FILE --check before a deployment. Unsupported settings cause startup to fail. Check mode does not contact workers or test certificate trust.

## Connections and compression

~~~text
keepalive 8
idle-ms 500
precompressed on
hide-server on
rewrite /manual /docs/index.html
~~~

- keepalive limits HTTP/1.1 requests per connection, from 1 to 100. Default 1 closes immediately. Errors, HTTP/1.0 and Connection: close end reuse. Idle connections occupy a worker. Start with low values, especially on Windows.
- idle-ms sets the wait for the next request, from 100 to 3000 milliseconds. Default 1000. Each request still passes through access checks and rate limits.
- hide-server on removes the Server header. It does not conceal the product on built-in pages or the optional status endpoint.
- rewrite accepts up to 32 exact paths. The first match changes the internal path once, preserving the query. Rules apply across hosts before file and gateway lookup. No regular expressions, chained rewrites, remote targets or per-directory configuration files. Use a file or directory index as the target. Avoid aliases to privileged endpoints.
- precompressed on loads .gz and .br siblings into the existing file budget. Clients negotiate with Accept-Encoding. Brotli wins equal quality preferences. The selected file has its own ETag, size and byte ranges. Direct sidecar URLs return 404. Without an acceptable variant and with identity disabled, TinyC returns 406. Regenerate sidecars whenever the original changes. TinyC trusts these files and never compresses during a request.

~~~sh
gzip -9 -c public/index.html > public/index.html.gz
brotli -f -o public/index.html.br public/index.html
./tinyc --config examples/static.conf.example
~~~

The Brotli command is optional. In another terminal:

~~~sh
curl -I -H 'Accept-Encoding: gzip' http://127.0.0.1:8787/home
curl -I -H 'Accept-Encoding: br' http://127.0.0.1:8787/
~~~

## Access controls

~~~text
allow 127.0.0.1/32
allow 192.168.1.0/24
deny 192.168.1.90/32
~~~

Up to 32 IPv4 network rules apply to the entire listener. Any allow rule makes other addresses forbidden. Deny wins even when an allow also matches. Use the actual network address with a CIDR prefix. The peer is the direct TCP client. Behind a proxy, apply visitor restrictions there too. TinyC ignores forwarded IP headers. Rate limits and network rules do not protect against connection or handshake floods.

## Graceful reloads

Use the optional Linux supervisor with Python 3. No Python process is needed for a standalone server.

~~~sh
python3 tools/supervise.py ./tinyc examples/static.conf.example &
pid=$!
kill -HUP "$pid"
kill -TERM "$pid"
~~~

Send HUP after changing files, certificates or configuration. The supervisor keeps the socket open, starts a fresh process and waits up to 10 seconds for readiness. A failed start leaves the previous process running. The old process gets up to 25 seconds to drain. Counters and rate buckets reset. Budget memory for both generations plus Python. The listener address and port must match the supervisor flags --bind and --port. Restart to change the listener. Only send HUP to the supervisor. The plain binary has no HUP handler.

For systemd see [supervised.service](https://github.com/PryceLabs/TinyC/blob/main/examples/supervised.service). Install the binary, public tree and tools/supervise.py under /opt/tinyc and the configuration at /etc/tinyc/site.conf. This unit is for static sites. After reload check the journal for Reload complete or Reload rejected.

## Error pages

TinyC includes plain HTML error pages that work without JavaScript, stylesheets or other files. Error responses use no-store and preserve the HTTP status. HEAD returns headers without the page body.

| Code | When TinyC sends it |
| --- | --- |
| 400 | Malformed request or invalid headers |
| 403 | Blocked by a listener access rule |
| 406 | No acceptable precompressed representation |
| 502 | Gateway unavailable or invalid output |
| 504 | Gateway exceeded its deadline |
| 404 | No file at this address |
| 405 | Method other than GET or HEAD |
| 408 | Incomplete form body |
| 411 | Missing form length |
| 413 | Form exceeds configured limit |
| 415 | Unsupported form encoding |
| 414 | Directory index path or redirect target too long |
| 416 | Unsatisfiable file range |
| 421 | Unknown virtual host |
| 429 | Client request budget exhausted |
| 431 | Request headers exceed the input buffer |
| 500 | Internal response formatting failed |
| 503 | Maintenance mode is enabled |
| 505 | Unsupported newer HTTP major version in the request line |

To customize a response, add a file named after its code, such as 404.html, 500.html or 503.html, directly inside that site's document root. Restart to load it. Missing pages fall back to built-in text. Early errors without a verified site, including 400, 421, 431 and 505, always use the generic page. A broken connection or TLS handshake can close without an HTTP response.

~~~sh
./tinyc --root ./site --port 8081 --maintenance 120
~~~

During maintenance, normal page requests receive 503 with Retry-After set to 120 seconds. The interval tells clients when to retry. Maintenance continues until restart without the option or with maintenance 0. The allowed range is 0 to 86400. An enabled /api/status still reports process health. Keep maintenance pages self-contained because requests for additional assets also receive 503.

~~~sh
curl -i http://127.0.0.1:8081/
~~~

## Native HTTPS

On Linux with a C11 compiler, Make and OpenSSL 3 development headers, build the optional executable from the source release. On Debian or Ubuntu the development package is libssl-dev. The normal make target stays independent of OpenSSL.

~~~sh
make tinyc-tls
make test-tls
./tinyc-tls --config https.conf --check
./tinyc-tls --config https.conf
~~~

Create https.conf before running the last two commands. Example for a local listener:

~~~text
bind 127.0.0.1
port 8443
root ./public
tls-cert /etc/tinyc/fullchain.pem
tls-key /etc/tinyc/privkey.pem
log errors
~~~

The same settings work as --tls-cert and --tls-key on the command line. Both paths are required to enable HTTPS. Omit both paths and all TLS policy options for plain HTTP. Missing files and mismatched pairs stop startup. Use a PEM certificate chain with the leaf first and an unencrypted PEM key readable only by the service and its administrator. Keep both outside every public directory and container build context.

One listener uses one certificate chain for all hostnames. Use a certificate covering each configured name. The TLS build accepts TLS 1.2 and 1.3 and serves HTTP/1.x. The handshake budget defaults to three seconds. Certificate issuance, renewal and DNS are external. Restart after replacing the files. The check command verifies loading and key pairing. Verify hostname, expiry and trust separately with a client. For example, replace example.org with a name on your certificate.

~~~sh
curl --resolve example.org:8443:127.0.0.1 https://example.org:8443/
~~~

The TLS test uses Python 3 and the openssl command to generate temporary loopback certificates. No test key is installed.

### TLS policy

| Setting | Default | Accepted values |
| --- | --- | --- |
| tls-min | 1.2 | 1.2 or 1.3 |
| handshake-ms | 3000 | 100 to 10000 |
| hsts | off | 0 disables the header, 1 to 31536000 sets max-age in seconds |

Enable HSTS only on working native HTTPS listeners after verifying the certificate and renewal process. It applies to the hostname beyond this one port. Removing the header does not clear an existing browser policy. Use the public TLS terminator for HSTS when running behind a proxy. See the [HTTPS example](https://github.com/PryceLabs/TinyC/blob/main/examples/https.conf.example).

## PHP and CGI

The full build supports read-only gateway routes and separate opt-in application routes. This section describes read-only routes. TinyC does not launch interpreters. It sends requests to existing workers over private Unix sockets. Routes are disabled until explicitly configured. Do not expose FPM or fcgiwrap directly to the network.

~~~sh
make tinyc-full
./tinyc-full --config examples/gateway.conf.example --check
./tinyc-full --config examples/gateway.conf.example
~~~

Prepare the directories, workers and scripts first. Use an unprivileged TinyC account, a separate worker account and administrator-owned scripts. Keep the script and socket directories unwritable by web users. Give only the TinyC service access to connect to each socket. Restrict filesystem access and outbound networking in the worker service. Size worker pools separately and set backend execution deadlines. A disconnected client does not guarantee a script stops.

~~~text
root /srv/tinyc/public
gateway-timeout 1500
gateway-limit 65536
gateway /hello /run/tinyc-php/worker.sock /srv/tinyc/scripts/hello.php
gateway /clock /run/tinyc-cgi/worker.sock /srv/tinyc/scripts/clock.cgi
~~~

1. Put an index.html in the public directory. Pick one explicit root and remove unused routes. Named sites cannot use gateways. Keep all scripts outside the public directory. Paths must be absolute, without spaces, symlinks or dot segments. Files must be regular, single-link and not group or world writable.
2. For PHP, adapt the [example FPM pool](https://github.com/PryceLabs/TinyC/blob/main/examples/php-fpm.pool.example) to your PHP installation and service accounts. Validate the pool with your distribution's php-fpm config test. Make hello.php output a small page, for example the following.
3. For CGI, use a private fcgiwrap service restricted to the intended scripts. Make the configured script executable. It must emit a Content-Type header, a blank line and a body using CRLF header endings.
4. Check the configuration, start TinyC and test the exact configured URL. A successful --check validates the file paths but does not start PHP or CGI.

~~~php
<?php
header('Content-Type: text/plain');
echo 'Hello from PHP';
~~~

**Read-only gateway limits.** Up to 16 exact routes shared with application routes. GET and HEAD only. Query strings up to 2048 bytes. No request body, cookie forwarding, sessions, arbitrary request headers or uploads. Only successful HTML, plain text and JSON responses are accepted. TinyC discards backend cookies and rejects redirects and unsupported response types. Dynamic responses use no-store. The gateway timeout covers the socket exchange, from 100 to 10000 ms, default 2000. Output including headers is bounded by gateway-limit, from 1024 to 1048576 bytes, default 262144. Response headers are limited to 8192 bytes. These settings do not sandbox a worker.

Run the protocol tests with python3 tests/gateway.py ./tinyc-full. For integration checks, append paths to php-cgi and fcgiwrap. The test uses temporary local sockets and cleans up its workers. Review [PHP-FPM pool settings](https://www.php.net/manual/en/install.fpm.configuration.php) and [fcgiwrap configuration](https://manpages.debian.org/bookworm/fcgiwrap/fcgiwrap.8.en.html) when setting up workers.

## Forms, uploads and login sessions

Build with make tinyc-full on Linux. The default static binary and Docker images have no script execution or POST routes. An existing gateway directive stays read-only. Use a dedicated HTTPS hostname and one trusted application per instance.

~~~text
app-origin https://account.example.org:8443
application /account /run/tinyc-account/worker.sock /srv/tinyc/scripts/account.php
body-limit 196608
~~~

Start with the [application configuration](https://github.com/PryceLabs/TinyC/blob/main/examples/application.conf.example), [PHP-FPM pool](https://github.com/PryceLabs/TinyC/blob/main/examples/account.pool.example) and [single-account PHP example](https://github.com/PryceLabs/TinyC/blob/main/examples/private/account.php). They are templates. No account or default password is installed.

1. Create a private worker account and separate service account. Keep scripts administrator-owned and outside the public directory. Give the worker private sessions and uploads directories with mode 0700. Configure quotas and cleanup. Set up the Unix socket directory and permissions for the selected service accounts.
2. Provide a password hash from PHP password_hash through TINYC_PASSWORD_HASH in the FPM service environment. Keep the password and hash out of the public tree, logs, shell history and Git. Without this value the example denies login. Use a persistent private vault and configure its key as described below.
3. Supply the certificate chain and key to TinyC, adapt the bind address and set the exact browser origin without a trailing slash. Omit the default port for HTTPS. Native TLS is mandatory. Forwarded headers do not substitute for TLS or the browser Origin.
4. Validate the private pool using the distribution's FPM configuration check. Validate TinyC with ./tinyc-full --config account.conf --check. Start the worker and TinyC separately. Test on a private listener before routing visitors to it.

### Request and session rules

- Forms use application/x-www-form-urlencoded or multipart/form-data with an unquoted boundary. A matching Origin and single Content-Length are required. No chunked POST, Expect, request compression or POST connection reuse. Use a CSRF token inside each authenticated form.
- body-limit covers the entire form including multipart overhead. Default 1048576 bytes, range 1 to 4194304. Each worker buffers at most one body before sending it to FastCGI. Four concurrent submissions at the default cap can use 4 MiB for request bodies alone. Align backend limits with TinyC.
- The example encrypts and retains nonempty UTF-8 text up to 128 KiB in private storage. It never uses the client filename for storage. TinyC transports binary multipart content, and applications decide which formats to accept and retain.
- Only __Host-TinyC passes to the worker. TinyC rebuilds that cookie with Secure, HttpOnly, SameSite=Strict and Path=/. No Domain, persistent lifetime, general cookie passthrough or bearer forwarding. Use an opaque ID of 22 to 128 letters, digits, commas, hyphens or underscores. An empty or deleted ID clears the cookie.
- The sample uses PHP strict sessions, password_verify, session rotation and CSRF tokens. It signs out after 15 minutes idle or eight hours total. Authenticated pages use no-store. All application routes on this listener share the same session boundary.
- Application responses may use 200, 400, 403, 404, 422, 429, 503 or 303 with a local path. No external redirects. Applications must implement authorization, session storage and cleanup. CGI scripts receive the same bounded CONTENT_LENGTH, CONTENT_TYPE, QUERY_STRING and filtered HTTP_COOKIE via FastCGI.

Read the [first-party security review](https://github.com/PryceLabs/TinyC/blob/main/SECURITY-REVIEW.md) for tests, known limits and deployment responsibilities.

## Live demo API

[Create a temporary account](https://cassemble.nokaangel.dev/demo/) to try uploads with a real TinyC and PHP worker. No email or personal password is needed. **Save your one-time access code before signing out.** It works until expiry, and anyone with the code can sign in. Signing back in replaces the previous session. Use different browser profiles to try two accounts at once.

Each account gets 20 minutes from creation. Uploads and sign-ins never extend the deadline. After expiry, requests are denied and a scheduled job removes the account, session and files even when there is no traffic. Cleanup runs about every five seconds. Use Delete account and files to erase earlier. Browser downloads and copied codes are outside the server's control. This temporary service uses volatile storage and can reset earlier during maintenance. Use sample files only.

### Try the demo

1. Choose Create demo account. Copy the access code somewhere private if you want to return.
2. Choose Save sample or upload a nonempty UTF-8 text file. Each account holds up to eight files of 64 KiB each. Use Read, Download or Delete beside a file.
3. Try the Live API buttons. The page displays actual responses without showing the CSRF token or private sign-in code.
4. Sign out and sign back in with the code, or delete the account. If the code is lost, the service cannot recover it.

| Method and path | Purpose |
| --- | --- |
| GET /demo/api/session | Get current account, server time, fixed expiry and CSRF token |
| POST /demo/api/session | Form action=create, login, logout or erase. Login also requires code. Creation returns the access code once |
| GET /demo/api/files | List the signed-in account's files |
| GET /demo/api/files?id=ID | Read an owned file as plain text |
| POST /demo/api/files | Multipart action=upload with note, or form action=delete with id |

All writes require the matching browser Origin, the latest csrf form value and the secure session cookie. Reload session state after changing accounts. A missing or unowned file returns 404. Access without a valid account returns 403. Five consecutive failed codes for an account less than a minute apart trigger a one-minute cooldown. Creation is capped at 20 accounts per minute across the demo, with 128 active accounts total.

### How this deployment works

The [demo frontend](https://github.com/PryceLabs/TinyC/tree/main/examples/demo) calls two exact application routes served by a separate [TinyC full instance and PHP-FPM pool](https://github.com/PryceLabs/TinyC/tree/main/examples/temporary). The demo uses PDO SQLite and sodium in a private runtime directory. Access codes and session identifiers are stored as hashes. Names and contents are encrypted with an account- and file-specific key. The worker can decrypt them. Sizes, timestamps and random identifiers are metadata. No visitor files are placed under the document root.

The supplied service files describe the Linux demo installation. Adapt the hostname, paths, service users, PHP version and TLS trust before reuse. The demo listener is loopback-only. The included proxy configuration is specific to the shared demo host. Keep the sweep timer enabled. The opt-in smoke test in tests/demo.py creates two disposable accounts, checks owner isolation and erases them afterward.

## Private notes API

For a separate, persistent single-account installation, use [examples/private](https://github.com/PryceLabs/TinyC/tree/main/examples/private). This example needs TinyC full and a PHP worker without SQLite. It uses different endpoints and does not share accounts or data with the temporary demo.

### Private setup

1. Follow the application setup above with PHP 8.1 or newer and the sodium extension. Install both account.php and vault.php in /srv/tinyc/scripts, outside the document root. Point all three application directives in the example at account.php. The account is shared by all three routes. Use one dedicated origin for it.
2. Create /var/lib/tinyc-account/vault on a persistent local filesystem. Set ownership to the worker and mode 0700. Keep the session and upload temporary directories separate. The parent directory should be administrator-owned. Do not expose any of them as a static site. The example pool sets TINYC_VAULT_DIR.
3. Set TINYC_VAULT_KEY to 64 random hexadecimal characters generated once, for example with openssl rand -hex 32. Supply it and TINYC_PASSWORD_HASH through the private FPM service environment. Never commit them. Keep the same key across restarts. Back up the key separately from the data and test restores. Lost keys cannot be recovered. Do not replace the key without first migrating the files.
4. Validate and start the pool and TinyC. Visit /account, sign in, save a text file, sign out and sign back in. Select a timestamp to read a note. Delete permanently removes its local copy. Backups can still contain it.

### Login limits and storage

The PHP example records failure times under a file lock shared by workers and sessions. Five failures in a rolling minute start a 60-second cooldown from the fifth check. Further attempts get 429 and Retry-After without extending it. Successful login clears failures. This limit protects one account on one host. It is independent of TinyC's per-address request budget. An attacker can temporarily lock the shared account. Use a separate identity system for multiple users.

The example accepts up to 64 nonempty text files or 4 MiB of plaintext in total, whichever comes first. Each file is limited to 128 KiB. TinyC's request limit also includes multipart overhead. The worker uses random IDs, sodium authenticated encryption, mode 0600 files and same-directory atomic publication. Original names are ignored. Times, count and approximate sizes remain visible to the filesystem administrator. Protect PHP temporary storage and backups separately. There is no automatic expiry. Quotas exclude temporary files and session data. After an interrupted write, review leftover hidden .tmp files with the worker stopped.

### Endpoints

| Request | Input and result |
| --- | --- |
| GET /api/status | Live TinyC counters when enabled. Disabled by default in the private example |
| GET /api/session | Get authenticated state and a CSRF token. Keep the session cookie |
| POST /api/session | Form fields action=login, password and csrf. Keep the new cookie and rotated token. For logout send action=logout and csrf |
| GET /api/files | Authenticated list with id, bytes and created (Unix seconds) |
| GET /api/files?id=ID | Authenticated plaintext response for a saved note |
| POST /api/files | Multipart action=upload, csrf and note. Returns id and bytes |
| POST /api/files | Form fields action=delete, csrf and id. Returns deleted=true |

Only send writes from the configured HTTPS origin. Browsers handle the cookie automatically. Include the latest CSRF value for each write. Use form encoding rather than JSON request bodies. The API returns JSON except for individual note contents and transport errors. Handle 403 for denied requests, 404 for missing files, 422 for invalid files or quota, 429 for throttling and 503 for unavailable storage or failed integrity checks.

Example from the private account page after signing in:

~~~js
const session = await fetch('/api/session').then(r => r.json());
const form = new FormData();
form.set('action', 'upload');
form.set('csrf', session.csrf);
form.set('note', new Blob(['Hello from TinyC'], {type: 'text/plain'}), 'note.txt');
const saved = await fetch('/api/files', {method: 'POST', body: form});
if (saved.ok) console.log(await saved.json());
~~~

## Caching and downloads

TinyC 1.4 reads each file once during startup and computes a weak ETag from its contents and size. A browser may keep a private copy but must check with the server before reuse. An unchanged file can return **304 Not Modified** with no body. A changed file returns **200** with the new contents after restart. Status responses, redirects and errors use no-store. Treat ETags as cache hints only. Use release checksums for file integrity.

Try these examples against a local demo in a POSIX shell. The first command reads the validator from the response.

~~~sh
url=http://127.0.0.1:8787/
tag=$(curl -fsSI "$url" | sed -n 's/^ETag: //p' | tr -d '\r')
curl -i -H "If-None-Match: $tag" "$url"
curl -i --range 0-31 "$url"
curl -i --range -16 "$url"
~~~

| Request | Result |
| --- | --- |
| GET with bytes=0-31 | 206 and the first 32 bytes, or fewer for a shorter file |
| GET with bytes=100- | 206 from byte 100 to the end if available |
| GET with bytes=-16 | 206 with up to 16 final bytes |
| Start at or beyond the end | 416 and the full length in Content-Range |
| HEAD with Range | Full response headers without a body |
| Multiple ranges, malformed syntax or If-Range | Full response when otherwise successful |

Ranges use zero-based, inclusive offsets. TinyC serves one range from memory per GET. Use versioned filenames when resuming downloads so a replacement file cannot be mixed with a previous version. If-Range requires stronger validation than TinyC provides.

## Small site example

A site can contain index.html, docs/index.html, style.css and 404.html. Keep the configuration outside that directory. Save this as site.conf alongside the site folder.

~~~text
bind 127.0.0.1
port 8081
root ./site
log errors
status off
~~~

~~~sh
./tinyc --config site.conf --check
./tinyc --config site.conf
~~~

In a second terminal, check the redirect, the index and the custom error page.

~~~sh
curl -I 'http://127.0.0.1:8081/docs?topic=install'
curl -I http://127.0.0.1:8081/docs/
curl -i http://127.0.0.1:8081/missing
~~~

Expect 308 with Location /docs/?topic=install, 200 for the index and 404 for the missing path. Redirects apply only to indexed directories on the selected host. Very long redirect targets may return 414. Use root-relative links in 404.html so its assets work at any depth.

## Keeping deployments small

The file cache is shared across Linux workers. Size your process for all configured sites together. Leave room for the file index, worker stacks and the runtime in addition to cached bytes. Use --check to review the file count and bytes before restarting. Monitor actual memory with the following Linux commands when using the supplied service.

~~~sh
systemctl show tinyc -p MemoryCurrent -p MemoryMax -p TasksCurrent
journalctl -u tinyc -n 20
~~~

For smaller binaries on Linux, build with size optimization and strip symbols. Keep a separate unstripped copy for debugging.

~~~sh
cc -std=c11 -Os -fstack-protector-strong -D_FORTIFY_SOURCE=3 -pthread server.c -o tinyc-small
strip tinyc-small
wc -c tinyc-small
./tinyc-small --check
~~~

## Supported file types

| Content | Extensions |
| --- | --- |
| Pages and code | html, css, js, mjs, wasm |
| Data and documents | json, txt, xml, pdf, webmanifest |
| Images | png, jpg, jpeg, gif, webp, ico, svg, avif |
| Fonts | woff, woff2 |

## Limits and security

The default build and published Docker images serve plain HTTP. Native HTTPS is available in the optional Linux build. Only the optional Linux full build supports explicit PHP or CGI routes. The application handles authentication and uploaded file contents. Keep it on a trusted network. Do not use it for credentials, sensitive data or untrusted tenants.

- Run as an unprivileged user. Use a trusted, read-only document tree. Keep credentials, backups, source and private files outside it. Every supported file in the tree can be public, including JSON and text files.
- The startup scan skips dot-prefixed entries, symbolic links, hard-linked files and unsupported extensions. Use ASCII letters, digits, hyphens, underscores, periods and tildes for names. URL paths are exact and case-sensitive. There is no percent decoding.
- The MIME type list is in `sites.h`. Up to 2,048 files, 16 directory levels, 8 MiB per file and 32 MiB of combined file content are supported. Other process memory is additional. Restart to reload edited files.
- Request handling uses a sorted in-memory lookup. Static paths and read-only gateways support GET and HEAD. Explicit application routes also support POST. Connections close after one response by default. Headers are capped at 8,191 bytes including the request line, with at most 64 fields and a three-second read budget.
- Content Security Policy permits same-origin assets and data images, blocks framing, restricts forms to the same origin on application responses and blocks forms elsewhere, and restricts inline scripts and styles. Use external scripts and stylesheets on the same origin.
- Linux uses four workers. Windows processes one connection at a time. Timeouts limit stalled clients but do not provide denial-of-service protection.

## Testing

Run `make test` on Linux or `python tests/smoke.py tinyc.exe` after building on Windows. The tests use Python 3 and its standard library to start a separate server on a temporary loopback port, validate routes and headers, and check concurrent status requests. On Windows also run `python tests/sites.py tinyc.exe` and `python tests/operations.py tinyc.exe` for site isolation, configuration, request limits and logging. Linux runs the static suites with `make test`. Run `python tests/features.py tinyc.exe` on Windows for negotiation, rewrites and keep-alive.

## Optional Linux service

Copy the executable and public directory to `/opt/tinyc/`. Install `tinyc.service` in `/etc/systemd/system/`, run `sudo systemctl daemon-reload`, then `sudo systemctl enable --now tinyc`. Check `systemctl status tinyc` to confirm startup.

## Benchmarking

With the default server running, use `ab -n 10000 -c 4 http://127.0.0.1:8787/` for a short loopback test. Report the machine, client count, throughput, latency and failed requests together. Loopback results exclude network latency.

## Docker nightly preview

From the repository root with Docker Compose v2 and Linux containers:

```sh
docker compose up --build -d --wait
curl http://127.0.0.1:8787/api/status
docker compose down
```

Open http://127.0.0.1:8787/ before stopping the service. Compose limits access
to this machine and runs TinyC as an unprivileged user with a read-only
filesystem, no Linux capabilities and a 64 MiB memory limit.

GitHub Actions builds on main pushes, manual runs and daily at 07:17 UTC.
For a prebuilt image, download tinyc-nightly-linux-amd64 from a successful
main run under Actions > TinyC. Extract the ZIP, then run these commands
in the repository with the extracted file present:

```sh
docker load -i tinyc-nightly.tar.gz
docker compose up --no-build -d --wait
```

Artifacts expire after seven days. The development tag tinyc:nightly
does not change stable releases. The image serves the bundled demo over
HTTP and exposes basic request and uptime counters at /api/status.

For an optional public preview, connect this repository as a Render
Blueprint using render.yaml. Render builds main after checks pass and
supplies PORT. The public demo exposes the same counters. Compose limits
apply only to local Compose runs.

## Stable Docker release

Download the Linux AMD64 archive, checksum and compose.stable.yaml from
[GitHub Releases](https://github.com/PryceLabs/TinyC/releases). For v1.8.0:

```sh
sha256sum -c tinyc-v1.8.0-linux-amd64.tar.gz.sha256
docker load -i tinyc-v1.8.0-linux-amd64.tar.gz
docker compose -f compose.stable.yaml up -d --wait
```

Open http://127.0.0.1:8786/. Stop with
`docker compose -f compose.stable.yaml down`. The archive provides both
tinyc:stable and tinyc:1.8.0. Loading a newer stable archive updates
the stable tag. Nightlies run independently on port 8787.

Maintainers publish by pushing a vMAJOR.MINOR.PATCH tag. GitHub Actions
runs Linux and Windows tests and checks the reloaded Docker archive
before creating the release.
