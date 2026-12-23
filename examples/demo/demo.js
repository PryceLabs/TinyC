'use strict';
const el = id => document.getElementById(id);
const sessionPath = '/demo/api/session', filesPath = '/demo/api/files';
let user, deadline = 0, busy = false;
function clearReader() {
  el('reader').hidden = true;
  el('name').textContent = el('content').textContent = '';
}
function hideCode() {
  el('secret').textContent = '';
  el('issued').hidden = true;
}
function clearPrivate() {
  clearReader();
  hideCode();
  el('file').value = el('code').value = '';
  el('list').replaceChildren();
  for (const id of ['response','count','who','timer']) el(id).textContent = '';
}
function tick() {
  if (!user?.account) return;
  const sec = Math.max(0, Math.ceil((deadline-Date.now())/1000));
  el('timer').textContent = Math.floor(sec/60)+':'+String(sec%60).padStart(2,'0')+' remaining';
  if (!sec) {
    clearPrivate();
    el('guest').hidden = false;
    el('account').hidden = true;
    user.account = null;
    el('notice').textContent = 'Demo expired. Create another account to start again.';
  }
}
setInterval(tick, 1000);
function showSession(data) {
  if (user?.account !== data.account) clearPrivate();
  user = {account:data.account, csrf:data.csrf};
  deadline = Date.now() + (data.expires-data.now)*1000;
  el('guest').hidden = !!data.account;
  el('account').hidden = !data.account;
  if (data.account) {
    el('who').textContent = 'Account '+data.account;
    if (data.code) {
      el('issued').hidden = false;
      el('secret').textContent = data.code;
    }
    tick();
  }
}
async function call(path, fields, inspect=false) {
  const opts = {cache:'no-store', signal:AbortSignal.timeout(12000)};
  if (fields) {
    opts.method='POST';
    // TinyC accepts the bare form media type. Let fetch generate multipart boundaries.
    if (!fields.note) opts.headers={'Content-Type':'application/x-www-form-urlencoded'};
    opts.body=fields.note ? new FormData() : new URLSearchParams();
    for (const [key,value] of Object.entries(fields)) opts.body.set(key,value);
    opts.body.set('csrf',user.csrf);
  }
  const r=await fetch(path,opts);
  const json=r.headers.get('content-type')?.includes('application/json');
  const data=json ? await r.json() : await r.text();
  if (inspect) {
    el('response').textContent='GET '+path+'\nHTTP '+r.status+'\n'+
      (json ? JSON.stringify(data,(key,v)=>['code','csrf'].includes(key)?undefined:v,2) : 'Response unavailable');
  }
  if (!r.ok) {
    if (r.status===403 && user?.account) await sync();
    const wait = r.headers.get('Retry-After');
    throw Error((data.error || 'Request failed ('+r.status+').')+(wait?' Retry in '+wait+' seconds.':''));
  }
  return data;
}
async function sync(inspect=false) {
  const data=await call(sessionPath,null,inspect);
  showSession(data);
  if (inspect) el('response').textContent='GET '+sessionPath+'\nHTTP 200\n'+
      JSON.stringify({account:data.account,expires:data.expires,now:data.now},null,2);
}
async function run(task) {
  if(busy) return;
  busy=true;
  el('notice').textContent='';
  document.querySelectorAll('button').forEach(b=>b.disabled=true);
  try {await task();}
  catch(e) {el('notice').textContent=e.message;}
  finally {busy=false;document.querySelectorAll('button').forEach(b=>b.disabled=false);tick();}
}
function action(id,task) {el(id).onclick=()=>run(task);}
function button(label,task) {
  const b=document.createElement('button');
  b.textContent=label;
  b.onclick=()=>run(task);
  return b;
}
async function list() {
  const data=await call(filesPath);
  if (!user.account) return;
  el('count').textContent=data.files.length+' of 8 files saved';
  el('list').replaceChildren();
  for(const f of data.files) {
    const row=document.createElement('div'), label=document.createElement('span');
    row.className='row';
    label.textContent=f.name+' ('+f.bytes+' bytes)';
    const path=filesPath+'?id='+encodeURIComponent(f.id);
    row.append(label,button('Read',async()=>{
      const text=await call(path);
      if(!user.account) return;
      el('name').textContent=f.name;
      el('content').textContent=text;
      el('reader').hidden=false;
    }),button('Download',async()=>{
      const text=await call(path);
      if(!user.account) return;
      const a=document.createElement('a');
      a.href=URL.createObjectURL(new Blob([text],{type:'text/plain'}));
      a.download=f.name;
      a.click();
      setTimeout(()=>URL.revokeObjectURL(a.href),3000);
    }),button('Delete',async()=>{
      if(!confirm('Delete '+f.name+'?')) return;
      await call(filesPath,{action:'delete',id:f.id});
      clearReader();
      el('response').textContent='';
      await list();
    }));
    el('list').append(row);
  }
}
async function change(action,code='') {
  if(!user) await sync();
  const data=await call(sessionPath,{action,code});
  showSession(data);
  if(user.account) await list();
}
async function save(note) {
  if(!note || !note.size || note.size>65536) throw Error('Choose a nonempty text file up to 64 KiB.');
  await call(filesPath,{action:'upload',note});
  el('file').value='';
  await list();
}
action('create',()=>change('create'));
action('login',()=>change('login',el('code').value.trim()));
action('logout',()=>change('logout'));
action('erase',()=>confirm('Delete this account and all its files now?') && change('erase'));
action('upload',()=>save(el('file').files[0]));
action('sample',()=>save(new File(['Hello from TinyC!'],'hello.txt',{type:'text/plain'})));
action('close',clearReader);
action('hide',hideCode);
action('copy',async()=>{await navigator.clipboard.writeText(el('secret').textContent);el('notice').textContent='Access code copied.';});
action('status',()=>call('/api/status',null,true));
action('session',()=>sync(true));
action('files',()=>call(filesPath,null,true));
el('code').onkeydown=e=>{if(e.key==='Enter') el('login').click();};
window.addEventListener('pageshow',e=>{if(e.persisted) location.reload();});
window.addEventListener('pagehide',clearPrivate);
run(async()=>{await sync(true);if(user.account) await list();});
