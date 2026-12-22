"""Run locally against isolated temporary document roots."""
from contextlib import contextmanager
from http.client import HTTPConnection
from pathlib import Path
from tempfile import TemporaryDirectory
import os
import socket
import subprocess
import sys
import time

exe = str(Path(sys.argv[1]).resolve())


@contextmanager
def running(*args):
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        port = s.getsockname()[1]
    process = subprocess.Popen([exe, "--port", str(port), *args])
    try:
        for _ in range(100):
            assert process.poll() is None
            try:
                with socket.create_connection(("127.0.0.1", port), timeout=1):
                    break
            except ConnectionRefusedError:
                time.sleep(.02)
        else:
            raise RuntimeError("Startup timed out")
        yield port
    finally:
        process.terminate()
        process.wait(timeout=5)


def get(path, host="a.test", expected=200, method="GET", check=None, **headers):
    conn = HTTPConnection("127.0.0.1", port, timeout=5)
    try:
        conn.request(method, path, headers={"Host": host, **headers})
        response = conn.getresponse()
        assert response.status == expected, (host, path, response.status)
        if check is not None:
            check.update(response.headers)
        return response.read()
    finally:
        conn.close()


with TemporaryDirectory() as d:
    base = Path(d)
    a, b = base / "a", base / "b"
    (a / "docs").mkdir(parents=True)
    b.mkdir()
    (a / "index.html").write_bytes(b"alpha")
    (a / "empty.txt").touch()
    (a / "404.html").write_bytes(b"missing")
    (a / "405.html").write_bytes(b"read only")
    (a / "503.html").write_bytes(b"closed")
    (a / "docs/index.html").write_bytes(b"docs")
    (a / "image.png").write_bytes(b"\x00\xff\x00")
    (b / "index.html").write_bytes(b"beta")
    (a / ".hidden.txt").write_bytes(b"hidden")
    (a / "source.php").write_bytes(b"source")
    secret = base / "private.txt"
    secret.write_bytes(b"private")
    os.link(secret, a / "linked.txt")
    if os.name != "nt":
        (a / "link.txt").symlink_to(secret)
        (a / "alias").symlink_to(b, target_is_directory=True)
    subprocess.run([exe, "--check", "--root", a], check=True, timeout=4)
    with running("--site", "a.test", a, "--site", "b.test", b) as port:
        assert get("/", "A.TEST:8080") == b"alpha"
        assert get("/", "b.test") == b"beta"
        assert get("/docs/") == b"docs"
        h = {}
        assert get("/docs?x=1", expected=308, check=h) == b""
        assert h["Location"] == "/docs/?x=1"
        get("/docs", "b.test", 404)
        get("//docs", expected=404)
        get("/", check=h)
        tag = h["ETag"]
        assert h["Cache-Control"] == "private, no-cache"
        assert get("/", expected=304, **{"If-None-Match": '"other", ' + tag}) == b""
        assert get("/", "b.test", **{"If-None-Match": tag}) == b"beta"
        get("/", expected=304, method="HEAD", **{"If-None-Match": "*"})
        for spec, body in [("1-2", b"lp"), ("2-", b"pha"), ("-2", b"ha"),
                           ("3-999999999999999999999", b"ha")]:
            assert get("/", expected=206, Range="bytes=" + spec, check=h) == body
        assert h["Content-Range"] == "bytes 3-4/5"
        get("/", expected=416, Range="bytes=5-", check=h)
        assert h["Content-Range"] == "bytes */5"
        get("/empty.txt", expected=416, Range="bytes=0-")
        get("/", expected=416, Range="bytes=-0")
        get("/", method="HEAD", Range="bytes=2-", check=h)
        assert h["Content-Length"] == "5"
        assert get("/", Range="bytes=1-2", **{"If-Range": tag}) == b"alpha"
        for spec in ["1-2,3-4", "3-1", "abc", "-"]:
            assert get("/", Range="bytes=" + spec) == b"alpha"
        assert get("/image.png") == b"\x00\xff\x00"
        get("/", "absent.test", 421)
        assert get("/", method="POST", expected=405) == b"read only"
        assert b"405 Method Not Allowed" in get("/", "b.test", 405, "POST")
        assert b"404 Not Found" in get("/gone", "b.test", 404)
        assert get("/gone", "b.test", 404, "HEAD") == b""
        for version, code in [(b"INVALID", 400), (b"HTTP/3.0", 505)]:
            with socket.create_connection(("127.0.0.1", port), timeout=4) as sock:
                sock.sendall(b"GET /private-name " + version + b"\r\nHost: a.test\r\n\r\n")
                data = sock.makefile("rb").read()
                assert data.startswith(f"HTTP/1.1 {code} ".encode())
                assert f"<h1>{code} ".encode() in data and b"private-name" not in data
        for path in ("/.hidden.txt", "/source.php", "/link.txt", "/linked.txt",
                     "/alias/", "/api/status"):
            assert get(path, expected=404) == b"missing"
        (a / "index.html").write_bytes(b"updated")
        assert get("/") == b"alpha"
    with running("--site", "a.test", a, "--site", "b.test", b, "--maintenance", "120") as port:
        assert get("/", expected=503, check=h) == b"closed"
        assert h["Retry-After"] == "120" and h["Cache-Control"] == "no-store"
        assert b"503 Service Unavailable" in get("/", "b.test", 503)
    with running("--root", a) as port:
        assert get("/", **{"If-None-Match": tag}) == b"updated"
        get("/api/status", expected=404)
    for options in (["--root", a, "--site", "a.test", b],
                    ["--site", "a.test", a, "--site", "A.test", b],
                    ["--site", "a.test", a, "--status"]):
        assert subprocess.run([exe, *options], capture_output=True, timeout=5).returncode == 2
    with (a / "oversize.txt").open("wb") as stream:
        stream.truncate(8 * 1024 * 1024 + 1)
    assert subprocess.run([exe, "--root", a], capture_output=True, timeout=5).returncode == 1
print("Site isolation and cache checks passed")
