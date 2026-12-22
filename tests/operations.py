"""Check configuration, rate limiting, privacy and recovery on loopback."""
from http.client import HTTPConnection
from pathlib import Path
import socket
import subprocess
import sys
import tempfile
import time

exe = str(Path(sys.argv[1]).resolve())
host = '127.0.0.1'
with tempfile.TemporaryDirectory() as tmp:
    config = Path(tmp) / 'tinyc.conf'
    content = Path(tmp) / 'public files'
    content.mkdir()
    (content / 'index.html').write_bytes(b'hello')
    subprocess.run([exe, '--check', '--config', 'tinyc.conf.example'], check=True, timeout=5)
    for text in ('port 8080', 'root public\nport 0', 'root public\nrate -1',
                 'root public\nburst 5', 'root public\nlog secret',
                 'root public\nunknown value', 'root public\nroot public',
                 'root public\0extra', 'root public\n#' + 'a'*32768):
        config.write_text(text)
        result = subprocess.run([exe, '--check', '--config', config], capture_output=True, timeout=5)
        assert result.returncode == 2, result
    with socket.socket() as sock:
        sock.bind((host, 0))
        port = sock.getsockname()[1]

    def get(path, code):
        client = HTTPConnection(host, port, timeout=4)
        try:
            client.request('GET', path, headers={'Cookie':'private-cookie'})
            response = client.getresponse()
            assert response.status == code, response.status
            if code == 429:
                assert response.getheader('Retry-After') == '1'
            return response.read()
        finally:
            client.close()

    for level in ('all', 'errors', 'off'):
        config.write_text(f'# integration test\nport {port}\nroot {content}\n'
                          f'rate 1\nburst 2\nlog {level}\nstatus off\n')
        process = subprocess.Popen([exe, '--config', config], stderr=subprocess.PIPE)
        try:
            for _ in range(100):
                assert process.poll() is None
                try:
                    assert get('/?private-query', 200) == b'hello'
                    break
                except ConnectionRefusedError:
                    time.sleep(.02)
            else:
                raise RuntimeError('Timed out')
            get('/api/status', 404)
            get('/', 429)
            if level == 'all':
                time.sleep(1.15)
                get('/', 200)
            time.sleep(.1)
        finally:
            process.terminate()
            _, log = process.communicate(timeout=5)
        if level == 'off':
            assert not log, log
        else:
            assert b'status=404' in log and b'status=429' in log, log
            assert (b'status=200' in log) == (level == 'all')
            assert all(s not in log for s in (b'127.0.0.1', b'private-', b'/api/status'))
print('Configuration, logging and rate-limit checks passed')
