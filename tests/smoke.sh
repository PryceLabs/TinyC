#!/bin/sh
set -eu
url=http://127.0.0.1:8787
./tinyc &
pid=$!
trap 'kill "$pid" 2>/dev/null || true; wait "$pid" 2>/dev/null || true' EXIT
sleep 1
kill -0 "$pid"
for file in index.html style.css app.js; do
  curl -fsS --max-time 4 "$url/$file" | cmp - "public/$file"
done
curl -fsS "$url/" | cmp - public/index.html
curl -fsSI "$url/" | grep -q '200 OK'
curl -fsS "$url/api/status" | grep -q '"uptime":'
test "$(curl -sS -o /dev/null -w '%{http_code}' "$url/server.c")" = 404
test "$(curl -sS -X POST -o /dev/null -w '%{http_code}' "$url/")" = 405
echo "TinyC smoke tests passed"
