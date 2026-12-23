"""Opt-in smoke test for a deployed temporary demo. Uses only new disposable accounts."""
import argparse
from http.client import HTTPSConnection
from urllib.parse import urlencode
import ssl
import json
import socket

parser = argparse.ArgumentParser()
parser.add_argument('host')
parser.add_argument('--local-cert', help='test local port 18443 using this certificate')
args = parser.parse_args()
origin = 'https://' + args.host
context = ssl.create_default_context(cafile=args.local_cert)


class Client:
    def __init__(self):
        self.cookie = ''
        self.csrf = ''
        self.call()

    def call(self, path='session', action=None, status=200, **fields):
        if args.local_cert:
            c = HTTPSConnection('tinyc-demo.local', 18443, context=context, timeout=8)
            c.sock = context.wrap_socket(socket.create_connection(('127.0.0.1', 18443), timeout=8),
                                         server_hostname='tinyc-demo.local')
        else:
            c = HTTPSConnection(args.host, context=context, timeout=8)
        headers = {'Host':args.host, 'Cookie':self.cookie, 'User-Agent':'TinyC demo verification'}
        body = None
        if action:
            headers['Origin'] = origin
            fields.update(action=action, csrf=self.csrf)
            if action == 'upload':
                headers['Content-Type'] = 'multipart/form-data; boundary=TinyDemoTest'
                text = fields.pop('note')
                parts = ''.join(f'--TinyDemoTest\r\nContent-Disposition: form-data; name="{k}"\r\n\r\n{v}\r\n'
                                for k, v in fields.items())
                body = (parts + '--TinyDemoTest\r\nContent-Disposition: form-data; name="note"; filename="demo.txt"\r\n'
                        'Content-Type: text/plain\r\n\r\n' + text + '\r\n--TinyDemoTest--\r\n').encode()
            else:
                body = urlencode(fields)
                headers['Content-Type'] = 'application/x-www-form-urlencoded'
        c.request('POST' if action else 'GET', '/demo/api/' + path, body, headers)
        r = c.getresponse()
        data = r.read()
        c.close()
        assert r.status == status, (path, action, status, r.status)
        assert 'no-store' in r.getheader('Cache-Control', '')
        if r.getheader('Set-Cookie'):
            raw = r.getheader('Set-Cookie')
            assert all(k in raw for k in ['HttpOnly', 'Secure', 'SameSite=Strict'])
            self.cookie = raw.split(';')[0]
        if r.getheader('Content-Type').startswith('text/plain'):
            return data
        result = json.loads(data)
        self.csrf = result.get('csrf', self.csrf)
        return result


a, b = Client(), Client()
one = a.call(action='create')
two = b.call(action='create')
assert one['account'] != two['account'] and one['expires'] - one['now'] == 1200
record = a.call('files', 'upload', note='Hello from TinyC!')
item = 'files?id=' + record['id']
assert a.call(item) == b'Hello from TinyC!'
assert b.call('files')['files'] == []
b.call(item, status=404)
b.call('files', 'delete', id=record['id'], status=404)
a.call(action='logout')
a.call(item, status=403)
assert a.call(action='login', code=one['code'])['expires'] == one['expires']
assert a.call(item) == b'Hello from TinyC!'
a.call('files', 'delete', id=record['id'])
a.call(item, status=404)
a.call(action='erase')
a.call(action='login', code=one['code'], status=403)
b.call(action='erase')
print('Verified separate accounts, fixed TTL, upload, owner-only read/delete, sign-out, return and erasure.')
