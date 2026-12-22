"""Transport, rewrite, precompressed file and Linux reload checks."""
from http.client import HTTPConnection
from pathlib import Path
from tempfile import TemporaryDirectory
import gzip
import socket
import subprocess
import sys
import time
import signal

exe = str(Path(sys.argv[1]).resolve())
with socket.socket() as probe:
    probe.bind(("127.0.0.1", 0))
    port = probe.getsockname()[1]


def wait_for(body):
    for _ in range(100):
        conn = HTTPConnection("127.0.0.1", port, timeout=2)
        try:
            conn.request("GET", "/alias")
            if conn.getresponse().read() == body:
                return
        except ConnectionRefusedError:
            pass
        finally:
            conn.close()
        time.sleep(.04)
    raise AssertionError(body)


with TemporaryDirectory() as folder:
    root = Path(folder)
    page = root / "file.txt"
    page.write_bytes(b"original")
    (root / "file.txt.gz").write_bytes(gzip.compress(page.read_bytes()))
    (root / "file.txt.br").write_bytes(b"br-fixture")
    cfg = root / "site.conf"
    config = (f"root {root}\nport {port}\nkeepalive 3\nidle-ms 500\n"
              "precompressed on\nrewrite /alias /file.txt\nhide-server on\n")
    cfg.write_text(config)
    for line in ("rewrite /alias /other", "rewrite /bad /../secret", "keepalive 101", "idle-ms 0",
                 "deny 127.0.0.0/33", "allow 127.0.0.1/8", "allow invalid"):
        cfg.write_text(config + line + "\n")
        assert subprocess.run([exe, "--check", "--config", cfg], capture_output=True).returncode
    cfg.write_text(config)
    supervised = sys.platform.startswith("linux")
    cmd = ([sys.executable, "tools/supervise.py", exe, cfg, "--port", str(port)]
           if supervised else [exe, "--config", cfg])
    process = subprocess.Popen(cmd)
    try:
        wait_for(b"original")
        c = HTTPConnection("127.0.0.1", port, timeout=3)
        c.connect()
        sock = c.sock
        for coding, expected in [("br;q=0, gzip", "gzip"), ("br, gzip;q=0.3", "br"),
                                 ("gzip;q=0", None)]:
            c.request("GET", "/alias?x=1", headers={"Accept-Encoding": coding})
            assert c.sock is sock
            r = c.getresponse()
            assert r.getheader("Content-Encoding") == expected
            assert r.getheader("Vary") == "Accept-Encoding" and not r.getheader("Server")
            body = r.read()
            if expected == "gzip":
                assert gzip.decompress(body) == b"original"
            else:
                assert body == (b"original" if not expected else b"br-fixture")
        assert c.sock is None
        with socket.create_connection(("127.0.0.1", port), timeout=3) as sock:
            sock.sendall(b"GET /alias HTTP/1.1\r\nHost: test\r\n\r\n"
                         b"GET /file.txt.gz HTTP/1.1\r\nHost: test\r\nConnection: close\r\n\r\n")
            data = sock.makefile("rb").read()
            assert b"originalHTTP/1.1 404" in data
        if supervised:
            page.write_bytes(b"new")
            cfg.write_text("invalid yes\n")
            process.send_signal(signal.SIGHUP)
            time.sleep(.5)
            wait_for(b"original")
            cfg.write_text(config.replace("precompressed on", "precompressed off"))
            process.send_signal(signal.SIGHUP)
            wait_for(b"new")
            cfg.write_text(config + "allow 127.0.0.0/8\ndeny 127.0.0.1/32\n")
            process.send_signal(signal.SIGHUP)
            for _ in range(100):
                c = HTTPConnection("127.0.0.1", port, timeout=2)
                c.request("GET", "/", headers={"X-Forwarded-For": "127.0.0.2"})
                r = c.getresponse()
                r.read()
                c.close()
                if r.status == 403:
                    break
                time.sleep(.04)
            assert r.status == 403
    finally:
        process.terminate()
        process.wait(timeout=8)
print("Keep-alive, negotiation, rewrites and applicable reload checks passed")
