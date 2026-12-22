# TinyC

A standalone HTTP server written in C. One executable listens on an IPv4 socket, serves the demo from memory and reports process statistics. No separate web server or runtime is required.

## Quick start with Docker

Choose **stable** for a released build, **nightly** for the latest tested main build, or **1.5.0** to pin this release. Images target Linux AMD64. Docker Desktop users should select Linux containers.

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

Use either a configuration file or command-line settings. Only `--check` can accompany `--config`. Restart after changes. The plain-text file is limited to 32 KiB. Use one directive per line. Blank lines and lines starting with `#` are ignored. Relative paths start at the working directory. Directory paths may include spaces, without quotes. Specify one `root` or one or more `site` lines. Other directives may appear once.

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

## Error pages

TinyC includes plain HTML error pages that work without JavaScript, stylesheets or other files. Error responses use no-store and preserve the HTTP status. HEAD returns headers without the page body.

| Code | When TinyC sends it |
| --- | --- |
| 400 | Malformed request or invalid headers |
| 404 | No file at this address |
| 405 | Method other than GET or HEAD |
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

The same settings work as --tls-cert and --tls-key on the command line. Both paths are required to enable HTTPS. Omitting both selects plain HTTP. Missing files and mismatched pairs stop startup. Use a PEM certificate chain with the leaf first and an unencrypted PEM key readable only by the service and its administrator. Keep both outside every public directory and container build context.

One listener uses one certificate chain for all hostnames. Use a certificate covering each configured name. The TLS build accepts TLS 1.2 and 1.3 and serves HTTP/1.x. It has a three-second handshake budget. Certificate issuance, renewal and DNS are external. Restart after replacing the files. The check command verifies loading and key pairing. Verify hostname, expiry and trust separately with a client. For example, replace example.org with a name on your certificate.

~~~sh
curl --resolve example.org:8443:127.0.0.1 https://example.org:8443/
~~~

The TLS test uses Python 3 and the openssl command to generate temporary loopback certificates. No test key is installed.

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

The default build and published Docker images serve plain HTTP. Native HTTPS is available in the optional Linux build. TinyC has no authentication, PHP, CGI or upload support. Keep it on a trusted network. Do not use it for credentials, sensitive data or untrusted tenants.

- Run as an unprivileged user. Use a trusted, read-only document tree. Keep credentials, backups, source and private files outside it. Every supported file in the tree can be public, including JSON and text files.
- The startup scan skips dot-prefixed entries, symbolic links, hard-linked files and unsupported extensions. Use ASCII letters, digits, hyphens, underscores, periods and tildes for names. URL paths are exact and case-sensitive. There is no percent decoding.
- The MIME type list is in `sites.h`. Up to 2,048 files, 16 directory levels, 8 MiB per file and 32 MiB of combined file content are supported. Other process memory is additional. Restart to reload edited files.
- Request handling uses a sorted in-memory lookup. Only GET and HEAD are supported. Connections close after one response. Headers are capped at 8,191 bytes including the request line, with at most 64 fields and a three-second read budget.
- Content Security Policy permits same-origin assets and data images, blocks framing and form submission, and restricts inline scripts and styles. Use external scripts and stylesheets on the same origin.
- Linux uses four workers. Windows processes one connection at a time. Timeouts limit stalled clients but do not provide denial-of-service protection.

## Testing

Run `make test` on Linux or `python tests/smoke.py tinyc.exe` after building on Windows. The tests use Python 3 and its standard library to start a separate server on a temporary loopback port, validate routes and headers, and check concurrent status requests. On Windows also run `python tests/sites.py tinyc.exe` and `python tests/operations.py tinyc.exe` for site isolation, configuration, request limits and logging. Linux runs all three suites with `make test`.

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
[GitHub Releases](https://github.com/PryceLabs/TinyC/releases). For v1.5.0:

```sh
sha256sum -c tinyc-v1.5.0-linux-amd64.tar.gz.sha256
docker load -i tinyc-v1.5.0-linux-amd64.tar.gz
docker compose -f compose.stable.yaml up -d --wait
```

Open http://127.0.0.1:8786/. Stop with
`docker compose -f compose.stable.yaml down`. The archive provides both
tinyc:stable and tinyc:1.5.0. Loading a newer stable archive updates
the stable tag. Nightlies run independently on port 8787.

Maintainers publish by pushing a vMAJOR.MINOR.PATCH tag. GitHub Actions
runs Linux and Windows tests and checks the reloaded Docker archive
before creating the release.
