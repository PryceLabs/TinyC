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

## Use

Open [the demo](http://127.0.0.1:8787/) or [server status](http://127.0.0.1:8787/api/status). Press Ctrl+C to stop.

| Option | Default | Purpose |
| --- | --- | --- |
| `--bind` | `127.0.0.1` | IPv4 address to listen on |
| `--port` | `8787` | TCP port from 1 to 65535 |
| `--help` | | Print usage and exit |

For example, run `./tinyc --bind 127.0.0.1 --port 8080` to use port 8080.

TinyC serves **plain HTTP**. It does not implement TLS or authentication. The default address accepts local connections only. Binding to `0.0.0.0` listens on every IPv4 interface. Use a trusted network for non-local demos.

## How it works

- Linux uses four worker threads. Windows processes one connection at a time.
- The server accepts GET and HEAD and closes each connection after a response.
- `/` and `/index.html` serve the same page. `/style.css` and `/app.js` are the other static routes.
- `server.c` defines the route table. Each file must exist at startup and be at most 1 MiB. Restart TinyC to reload changes.
- `/api/status` returns the version, GET and HEAD request count and uptime in seconds. These reset on restart.

## Testing

Run `make test` on Linux or `python tests/smoke.py tinyc.exe` after building on Windows. The tests use Python 3 and its standard library to start a separate server on a temporary loopback port, validate routes and headers, and check concurrent status requests.

## Optional Linux service

Copy the executable and public directory to `/opt/tinyc/`. Install `tinyc.service` in `/etc/systemd/system/`, run `sudo systemctl daemon-reload`, then `sudo systemctl enable --now tinyc`. Check `systemctl status tinyc` to confirm startup.

## Benchmarking

With the default server running, use `ab -n 10000 -c 4 http://127.0.0.1:8787/` for a short loopback test. Report the machine, client count, throughput, latency and failed requests together. Loopback results exclude network latency.
