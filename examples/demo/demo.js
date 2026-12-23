'use strict';
const el = id => document.getElementById(id);
async function refresh() {
  el('refresh').disabled = true;
  try {
    const response = await fetch('/api/status', { cache: 'no-store', credentials: 'omit' });
    if (!response.ok) throw new Error();
    el('live').textContent = JSON.stringify(await response.json(), null, 2);
  } catch {
    el('live').textContent = 'Status unavailable. Try again.';
  } finally {
    el('refresh').disabled = false;
  }
}
el('refresh').onclick = refresh;
refresh();

let signedIn = false;
let file = null;
const sample = 'Hello from TinyC!';
function show(request, status, data) {
  el('state').textContent = signedIn ? 'Signed in as demo' : 'Signed out';
  el('example').textContent = request + '\nHTTP ' + status + '\n\n' +
    (typeof data === 'string' ? data : JSON.stringify(data, null, 2));
  for (const id of ['read', 'remove']) el(id).disabled = !file;
  el('login').disabled = signedIn;
  el('logout').disabled = !signedIn;
  el('upload').disabled = !!file;
}
function session() {
  return { authenticated: signedIn, csrf: '(example token)' };
}
function privateCall(request, action) {
  if (!signedIn) return show(request, 403, {error:403});
  show(request, 200, action());
}
el('login').onclick = () => {
  signedIn = true;
  show('POST /api/session   action=login', 200, session());
};
el('logout').onclick = () => {
  signedIn = false;
  show('POST /api/session   action=logout', 200, {authenticated:false});
};
el('upload').onclick = () => privateCall('POST /api/files   action=upload', () => {
  file = {id:'18fc42bcb51dab1eef283202c97814be', bytes:sample.length, created:Math.floor(Date.now()/1000)};
  return {id:file.id, bytes:file.bytes};
});
el('files').onclick = () => privateCall('GET /api/files', () => ({files:file ? [file] : []}));
el('read').onclick = () => privateCall('GET /api/files?id=' + file.id, () => sample);
el('remove').onclick = () => privateCall('POST /api/files   action=delete', () => {
  file = null;
  return {deleted:true};
});
show('GET /api/session', 200, session());
