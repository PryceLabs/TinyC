"""Private integration test. Uses throwaway credentials, a loopback cert and private workers."""
from http.client import HTTPSConnection
from pathlib import Path
import os
import re
import secrets
import shutil
import socket
import ssl
import subprocess
import sys
import tempfile
import time
from urllib.parse import urlencode

host = '127.0.0.1'
with socket.socket() as probe:
    probe.bind((host, 0))
    port = probe.getsockname()[1]
origin = f'https://{host}:{port}'
form = 'application/x-www-form-urlencoded'
boundary = 'TinyCtestBoundary'
multipart = 'multipart/form-data; boundary=' + boundary


def request(code, body=None, cookie='', content=form, source=origin, path='/account'):
    c = HTTPSConnection(host, port, context=context, timeout=6)
    headers = {'Cookie': 'unrelated=example' + ('; ' + cookie if cookie else '')}
    if body is not None:
        headers['Content-Type'] = content
        if source:
            headers['Origin'] = source
    try:
        c.request('GET' if body is None else 'POST', path, body=body, headers=headers)
        r = c.getresponse()
        data = r.read()
        assert code == r.status, (path, code, r.status, data[:42])
        assert r.getheader('Cache-Control') == 'no-store'
        if code == 303:
            assert r.getheader('Location') == '/account'
        raw = r.getheader('Set-Cookie', '')
        if raw:
            assert raw.startswith('__Host-TinyC=')
            assert '; Path=/; Secure; HttpOnly; SameSite=Strict' in raw
            assert 'Domain' not in raw
        if body is not None:
            assert r.getheader('Connection') == 'close'
        return data, raw
    finally:
        c.close()


def token(data):
    return re.search(b'name="csrf" value="([0-9a-f]{64})"', data)[1].decode()


def upload(key, payload):
    return (f'--{boundary}\r\nContent-Disposition: form-data; name="csrf"\r\n\r\n{key}\r\n'
            f'--{boundary}\r\nContent-Disposition: form-data; name="action"\r\n\r\nupload\r\n'
            f'--{boundary}\r\nContent-Disposition: form-data; name="note"; filename="note.txt"\r\n'
            'Content-Type: text/plain\r\n\r\n').encode() + payload + f'\r\n--{boundary}--\r\n'.encode()


with tempfile.TemporaryDirectory() as tmp:
    base = Path(tmp)
    cert, key = base / 'server.pem', base / 'server.key'
    subprocess.run(['openssl', 'req', '-x509', '-newkey', 'ec', '-pkeyopt',
                    'ec_paramgen_curve:P-256', '-nodes', '-days', '1', '-subj', '/CN=localhost',
                    '-addext', 'subjectAltName=IP:127.0.0.1', '-keyout', key, '-out', cert], check=True)
    context = ssl.create_default_context(cafile=str(cert))
    secret = secrets.token_hex(16)
    digest = subprocess.check_output(['php', '-n', '-r',
        'echo password_hash(trim(fgets(STDIN)), PASSWORD_DEFAULT);'], input=secret, text=True)
    shutil.copyfile('examples/private/account.php', base / 'account.php')
    (base / 'account.php').chmod(0o600)
    cgi = base / 'echo.cgi'
    cgi.write_text('#!/bin/sh\nprintf "Content-Type: text/plain\\r\\n\\r\\n"\ncat\n')
    cgi.chmod(0o700)
    config = base / 'test.conf'
    app = (f'root public\nport {port}\napp-origin {origin}\nbody-limit 150000\n'
           f'application /account {base}/php.sock {base}/account.php\n'
           f'application /echo {base}/cgi.sock {cgi}\n')
    config.write_text(app)
    assert subprocess.run([sys.argv[1], '--check', '--config', config], capture_output=True).returncode
    config.write_text(app + f'tls-cert {cert}\ntls-key {key}\n')
    processes = []
    try:
        if 'fpm' in Path(sys.argv[2]).name:
            pool = base / 'private-fpm.conf'
            pool.write_text(f'[global]\nerror_log={base}/log\n[private]\nlisten={base}/php.sock\n'
                            'listen.mode=0600\npm=static\npm.max_children=1\nclear_env=yes\n'
                            'env[TINYC_PASSWORD_HASH]=$TINYC_PASSWORD_HASH\n'
                            f'php_admin_value[session.save_path]={base}\n'
                            f'php_admin_value[upload_tmp_dir]={base}\n')
            cmd = [sys.argv[2], '-n', '-F', '-y', str(pool)]
        else:
            cmd = [sys.argv[2], '-n', '-d', f'session.save_path={base}',
                   '-d', f'upload_tmp_dir={base}', '-b', str(base / 'php.sock')]
        processes.append(subprocess.Popen(cmd, env=dict(os.environ, TINYC_PASSWORD_HASH=digest)))
        processes.append(subprocess.Popen([sys.argv[3], '-s', 'unix:' + str(base / 'cgi.sock')]))
        processes.append(subprocess.Popen([sys.argv[1], '--config', config]))
        for _ in range(150):
            assert all(p.poll() is None for p in processes)
            if (base / 'php.sock').exists() and (base / 'cgi.sock').exists():
                try:
                    page, raw = request(200)
                    break
                except ConnectionRefusedError:
                    pass
            time.sleep(.02)
        else:
            raise RuntimeError("Test workers did not start")
        initial = raw.split(';')[0]
        assert initial and b'Password' in page
        csrf = token(page)
        request(403, b'a=b', source='')
        request(400, b'a=b', initial + '; ' + initial)
        request(403, urlencode(dict(action='login', password='incorrect', csrf=csrf)).encode(), initial)
        request(403, b'a=b', source='https://other.invalid')
        request(415, b'a=b', content='text/plain')
        request(405, b'a=b', path='/')
        request(403, b'action=login', initial)
        request(413, b'x' * 150001)
        assert request(200, b'field=hello', path='/echo')[0] == b'field=hello'
        login = urlencode(dict(action='login', password=secret, csrf=csrf)).encode()
        _, raw = request(303, login, initial)
        active = raw.split(';')[0]
        assert active and active != initial
        assert b'Password' in request(200, cookie=initial)[0]
        page, _ = request(200, cookie=active)
        assert b'Signed in' in page
        csrf = token(page)
        request(422, upload(csrf, b'a\0b'), active, multipart)
        request(303, upload(csrf, b'z' * 100000), active, multipart)
        assert b'Accepted 100000 bytes' in request(200, cookie=active)[0]
        _, raw = request(303, urlencode(dict(action='logout', csrf=csrf)).encode(), active)
        assert 'Max-Age=0' in raw
        assert b'Password' in request(200, cookie=active)[0]
        print('Verified form, CGI POST, CSRF, session rotation and expiry on logout, multipart and limits')
    finally:
        for p in reversed(processes):
            p.terminate()
            p.wait(timeout=5)
