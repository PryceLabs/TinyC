"""Exercise the optional HTTPS listener with short-lived local certificates."""
from concurrent.futures import ThreadPoolExecutor
from http.client import HTTPSConnection
from pathlib import Path
import socket
import ssl
import subprocess
import sys
import tempfile
import time

exe = str(Path(sys.argv[1]).resolve())
host = "127.0.0.1"
with tempfile.TemporaryDirectory() as folder:
    root = Path(folder)
    for name in ("server", "other"):
        subprocess.run(["openssl", "req", "-x509", "-newkey", "ec",
                        "-pkeyopt", "ec_paramgen_curve:P-256", "-nodes", "-days", "1",
                        "-subj", "/CN=localhost", "-addext", "subjectAltName=IP:127.0.0.1",
                        "-keyout", root / (name + ".key"), "-out", root / (name + ".pem")],
                       check=True, timeout=10)
    cert, key = root / "server.pem", root / "server.key"
    for args in (["--tls-min", "1.2"], ["--hsts", "300"], ["--tls-cert", cert], ["--tls-key", key],
                 ["--tls-cert", cert, "--tls-key", root / "other.key"]):
        assert subprocess.run([exe, "--check", *args], capture_output=True, timeout=5).returncode
    with socket.socket() as s:
        s.bind((host, 0))
        port = s.getsockname()[1]
    config = root / "site.conf"
    config.write_text(f"port {port}\nroot public\nhsts 300\nkeepalive 3\nhandshake-ms 2500\ntls-cert {cert}\ntls-key {key}\n")
    subprocess.run([exe, "--config", config, "--check"], check=True, timeout=5)
    server = subprocess.Popen([exe, "--config", config])
    try:
        for _ in range(100):
            assert server.poll() is None
            try:
                with socket.create_connection((host, port), timeout=4) as s:
                    s.sendall(b"GET / HTTP/1.0\r\n\r\n")
                    try:
                        assert not s.recv(32).startswith(b"HTTP/")
                    except ConnectionResetError:
                        pass
                break
            except ConnectionRefusedError:
                time.sleep(.03)
        else:
            raise RuntimeError("TLS listener did not start")

        def fetch(i):
            context = ssl.create_default_context(cafile=str(cert))
            context.minimum_version = context.maximum_version = (
                ssl.TLSVersion.TLSv1_2 if i % 2 else ssl.TLSVersion.TLSv1_3)
            conn = HTTPSConnection(host, port, timeout=5, context=context)
            try:
                conn.request("GET", "/" if i % 3 else "/missing")
                response = conn.getresponse()
                body = response.read()
                assert response.getheader("Strict-Transport-Security") == "max-age=300"
                if i % 3:
                    assert response.status == 200 and body == Path("public/index.html").read_bytes()
                    saved = conn.sock
                    conn.request("HEAD", "/")
                    second = conn.getresponse()
                    assert saved and saved is conn.sock and second.read() == b""
                else:
                    assert response.status == 404 and b"404 Not Found" in body
            finally:
                conn.close()

        with ThreadPoolExecutor(max_workers=6) as pool:
            list(pool.map(fetch, range(24)))
    finally:
        server.terminate()
        server.wait(timeout=5)
print("Verified TLS 1.2 and 1.3, certificate checks and concurrent HTTPS requests")
