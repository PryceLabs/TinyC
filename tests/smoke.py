"""TinyC integration tests using the Python standard library."""
from concurrent.futures import ThreadPoolExecutor
from http.client import HTTPConnection
import json
from pathlib import Path
import socket
import subprocess
import sys
import time

exe = str(Path(sys.argv[1]).resolve())
host = "127.0.0.1"
for args in (["--port", "0"], ["--port", "65536"], ["--port", "80x"], ["--bind", "invalid"]):
    assert subprocess.run([exe, *args], capture_output=True, timeout=4).returncode == 2
with socket.socket() as sock:
    sock.bind((host, 0))
    port = sock.getsockname()[1]


def request(path, method="GET", status=200):
    conn = HTTPConnection(host, port, timeout=5)
    try:
        conn.request(method, path)
        response = conn.getresponse()
        assert response.status == status, (path, response.status)
        assert "frame-ancestors 'none'" in response.getheader("Content-Security-Policy", "")
        assert response.getheader("Referrer-Policy") == "no-referrer"
        return response.read()
    finally:
        conn.close()


process = subprocess.Popen([exe, "--bind", host, "--port", str(port)])
try:
    for _ in range(100):
        assert process.poll() is None, "startup failed"
        try:
            page = request("/")
            break
        except ConnectionRefusedError:
            time.sleep(.02)
    else:
        raise RuntimeError("startup timed out")
    assert page == Path("public/index.html").read_bytes()
    for name in ("index.html", "style.css", "app.js"):
        assert request("/" + name + "?v=2") == Path("public", name).read_bytes()
    assert request("/", "HEAD") == b""
    request("/server.c", status=404)
    request("/", "POST", 405)
    with ThreadPoolExecutor(max_workers=8) as clients:
        rows = [json.loads(body) for body in clients.map(request, ["/api/status"] * 64)]
    assert len({row["requests"] for row in rows}) == 64
    assert all(row["uptime"] >= 0 for row in rows)
    version = subprocess.check_output([exe, "--version"], text=True, timeout=4).strip()
    assert version.startswith("TinyC/") and all(row["server"] == version for row in rows)
    print("TinyC standalone checks passed")
finally:
    process.terminate()
    process.wait(timeout=5)
