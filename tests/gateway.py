"""Run on Linux. Pass optional absolute paths to php-cgi and fcgiwrap for integration tests."""
from http.client import HTTPConnection
from pathlib import Path
from tempfile import TemporaryDirectory
import socket
import subprocess
import sys
import time
import threading


def fake_backend(listener):
    for mode in ["success", "bad", "timeout", "large"]:
        conn, _ = listener.accept()
        with conn:
            stream = conn.makefile("rb")
            while True:
                header = stream.read(8)
                assert len(header) == 8
                stream.read(int.from_bytes(header[4:6], "big") + header[6])
                if header[1] == 5:
                    break
            if mode == "timeout":
                time.sleep(.6)
                continue
            body = b"Content-Type: text/plain\r\nSet-Cookie: bad=1\r\n\r\nhello"
            if mode == "bad":
                body = b"Status: 500 Error\r\nContent-Type: text/plain\r\n\r\nprivate"
            if mode == "large":
                body += b"X" * 3000
            conn.sendall(b"\1\6\0\1" + len(body).to_bytes(2, "big") + b"\0\0" + body +
                         b"\1\3\0\1\0\10\0\0" + bytes(8))


def check(path, status, expected=None, method="GET"):
    c = HTTPConnection("127.0.0.1", port, timeout=3)
    try:
        c.request(method, path, headers={"Cookie": "secret=1"})
        r = c.getresponse()
        b = r.read()
        assert r.status == status, (path, r.status, b)
        assert not r.getheader("Set-Cookie") and b"private" not in b
        if expected is not None:
            assert b == expected, (path, b)
    finally:
        c.close()


with TemporaryDirectory() as tmp, socket.socket(socket.AF_UNIX) as listener:
    base = Path(tmp)
    www = base / "public"
    www.mkdir()
    (www / "index.html").write_bytes(b"home")
    (www / "hidden.php").write_bytes(b"private")
    with socket.socket() as probe:
        probe.bind(("127.0.0.1", 0))
        port = probe.getsockname()[1]
    for name in ("test.php", "test.cgi"):
        (base / name).touch(mode=0o600)
    config = base / "site.conf"
    config.write_text(f"port {port}\nroot {www}\ngateway-timeout 500\ngateway-limit 2048\n"
                      f"gateway /test {base}/mock.sock {base}/test.php\n"
                      f"gateway /php {base}/php.sock {base}/test.php\n"
                      f"gateway /cgi {base}/cgi.sock {base}/test.cgi\n")
    invalid = base / "invalid.conf"
    invalid.write_text(f"root {www}\ngateway /bad {base}/mock.sock {www}/hidden.php\n")
    assert subprocess.run([sys.argv[1], "--check", "--config", invalid],
                          capture_output=True).returncode
    listener.bind(str(base / "mock.sock"))
    listener.listen()
    worker = threading.Thread(target=fake_backend, args=(listener,), daemon=True)
    worker.start()
    server = subprocess.Popen([sys.argv[1], "--config", config])
    children = [server]
    try:
        for _ in range(100):
            assert server.poll() is None
            try:
                check("/", 200, b"home")
                break
            except ConnectionRefusedError:
                time.sleep(.02)
        check("/hidden.php", 404)
        check("/test/more", 404)
        check("/test", 405, method="POST")
        check("/php", 502)
        check("/test", 200, b"hello")
        check("/test", 502)
        check("/test", 504)
        check("/test", 502)
        if len(sys.argv) == 4:
            (base / "test.php").write_text(
                '<?php header("Content-Type: text/plain"); echo $_GET["a"], count($_COOKIE);')
            cgi = base / "test.cgi"
            cgi.write_text('#!/bin/sh\nprintf "Content-Type: text/plain\\r\\n\\r\\n%s" "$QUERY_STRING"\n')
            cgi.chmod(0o700)
            children.append(subprocess.Popen([sys.argv[2], "-n", "-b", str(base / "php.sock")]))
            children.append(subprocess.Popen([sys.argv[3], "-s", "unix:" + str(base / "cgi.sock")]))
            for _ in range(100):
                if all((base / name).exists() for name in ("php.sock", "cgi.sock")):
                    break
                time.sleep(.03)
            check("/php?a=ok", 200, b"ok0")
            check("/cgi?a=ok", 200, b"a=ok")
            print("PHP and CGI integration passed")
    finally:
        for child in children:
            child.terminate()
            child.wait(timeout=4)
print("FastCGI routing, limits, timeout and error checks passed")
