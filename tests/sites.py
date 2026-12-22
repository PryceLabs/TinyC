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


def get(path, host="a.test", expected=200):
    conn = HTTPConnection("127.0.0.1", port, timeout=5)
    try:
        conn.request("GET", path, headers={"Host": host})
        response = conn.getresponse()
        assert response.status == expected, (host, path, response.status)
        return response.read()
    finally:
        conn.close()


with TemporaryDirectory() as d:
    base = Path(d)
    a, b = base / "a", base / "b"
    (a / "docs").mkdir(parents=True)
    b.mkdir()
    (a / "index.html").write_bytes(b"alpha")
    (a / "404.html").write_bytes(b"missing")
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
        assert get("/image.png") == b"\x00\xff\x00"
        get("/", "absent.test", 421)
        for path in ("/.hidden.txt", "/source.php", "/link.txt", "/linked.txt",
                     "/alias/", "/docs", "/api/status"):
            assert get(path, expected=404) == b"missing"
        (a / "index.html").write_bytes(b"updated")
        assert get("/") == b"alpha"
    with running("--root", a) as port:
        assert get("/") == b"updated"
        get("/api/status", expected=404)
    for options in (["--root", a, "--site", "a.test", b],
                    ["--site", "a.test", a, "--site", "A.test", b],
                    ["--site", "a.test", a, "--status"]):
        assert subprocess.run([exe, *options], capture_output=True, timeout=5).returncode == 2
    with (a / "oversize.txt").open("wb") as stream:
        stream.truncate(8 * 1024 * 1024 + 1)
    assert subprocess.run([exe, "--root", a], capture_output=True, timeout=5).returncode == 1
print("Site isolation and cache checks passed")
