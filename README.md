# TinyC

A standalone HTTP server written in C. One executable listens on an IPv4 socket, serves the demo from memory and reports process statistics. No separate web server or runtime is required.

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

For example, `my-site/docs/index.html` is available at `http://127.0.0.1:8080/docs/`. Include the trailing slash for directory indexes. A root-level `404.html` provides a custom error page. TinyC never generates a directory listing.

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

## Limits and security

TinyC serves **plain HTTP**. There is no TLS, authentication, PHP, CGI or upload support. Keep it on a trusted network. Do not use it for credentials, sensitive data or untrusted tenants.

- Run as an unprivileged user. Use a trusted, read-only document tree. Keep credentials, backups, source and private files outside it. Every supported file in the tree can be public, including JSON and text files.
- The startup scan skips dot-prefixed entries, symbolic links, hard-linked files and unsupported extensions. Use ASCII letters, digits, hyphens, underscores, periods and tildes for names. URL paths are exact and case-sensitive. There is no percent decoding.
- The MIME type list is in `sites.h`. Up to 2,048 files, 16 directory levels, 8 MiB per file and 32 MiB of combined file content are supported. Other process memory is additional. Restart to reload edited files.
- Request handling uses a sorted in-memory lookup. Only GET and HEAD are supported. Connections close after one response. Headers are capped at 8,191 bytes including the request line, with at most 64 fields and a three-second read budget.
- Content Security Policy permits same-origin assets and data images, blocks framing and form submission, and restricts inline scripts and styles. Use external scripts and stylesheets on the same origin.
- Linux uses four workers. Windows processes one connection at a time. Timeouts limit stalled clients but do not provide denial-of-service protection.

## Testing

Run `make test` on Linux or `python tests/smoke.py tinyc.exe` after building on Windows. The tests use Python 3 and its standard library to start a separate server on a temporary loopback port, validate routes and headers, and check concurrent status requests. On Windows also run `python tests/sites.py tinyc.exe` for virtual hosts and file isolation. Linux runs both suites with `make test`.

## Optional Linux service

Copy the executable and public directory to `/opt/tinyc/`. Install `tinyc.service` in `/etc/systemd/system/`, run `sudo systemctl daemon-reload`, then `sudo systemctl enable --now tinyc`. Check `systemctl status tinyc` to confirm startup.

## Benchmarking

With the default server running, use `ab -n 10000 -c 4 http://127.0.0.1:8787/` for a short loopback test. Report the machine, client count, throughput, latency and failed requests together. Loopback results exclude network latency.
