# TinyC

A small HTTP server written in C. TinyC serves a single page, its CSS and JavaScript, and a JSON status endpoint using TCP sockets. The Linux build uses four worker threads. It requires no external HTTP library.

## Run locally on Linux

Install a C11 compiler and Make, then run these commands from the repository root.

```sh
make
make run
```

Open http://127.0.0.1:8787/ or run `curl http://127.0.0.1:8787/api/status`. The JSON response includes a request count and uptime in seconds since startup. Stop with Ctrl+C. Run `make test` with port 8787 free and curl installed.

## How it works

- `server.c` handles GET and HEAD. Each response closes the connection.
- Only the three files in the route table and the status endpoint are served. Each file is limited to 1 MiB.
- `public/` contains the demo. Edit the files and refresh the browser.
- The optional Windows code path uses Winsock and handles one connection at a time.

## Hosting

Keep TinyC bound to loopback. The included service expects the executable and public directory under `/opt/cassemble`. The Caddy example terminates HTTPS and proxies requests to port 8787. Change the hostname before using the example on another domain. Deployments are manual.

## Performance

A short Linux loopback test completed 240,000 homepage requests in 5.04 seconds (about 47,650 requests per second) with zero failed requests. Four ApacheBench processes ran concurrently, each using `ab -n 60000 -c 4 http://127.0.0.1:8787/`. The result excludes TLS, reverse proxy and internet traffic. It is specific to the small demo page and test machine.
