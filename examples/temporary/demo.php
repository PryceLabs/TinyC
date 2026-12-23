<?php
// Separate, short-lived demo. Never place this script or its state in public/.
declare(strict_types=1);
umask(0077);
ini_set('display_errors', '0');
const TTL = 1200;
const COOKIE = '__Host-TinyC';
const MAX_FILES = 8;
const MAX_BYTES = 65536;
const CAPACITY = 128;

function sql(string $statement, mixed ...$values): PDOStatement {
    global $db;
    $q = $db->prepare($statement);
    $q->execute($values);
    return $q;
}
function send(array $body, int $code = 200): never {
    global $db;
    $json = json_encode($body, JSON_THROW_ON_ERROR);
    $db->commit();
    header('Content-Type: application/json');
    http_response_code($code);
    exit($json);
}
function fail(string $message, int $status = 400): never {
    send(['error'=>$message], $status);
}
function freshCookie(): string {
    $value = bin2hex(random_bytes(32));
    setcookie(COOKIE, $value, ['path'=>'/', 'secure'=>true, 'httponly'=>true, 'samesite'=>'Strict']);
    return $value;
}
function digest(string $token): string {
    return hash('sha256', $token);
}
function csrf(string $cookie): string {
    global $key;
    return hash_hmac('sha256', 'csrf:'.$cookie, $key);
}
function state(?array $user, string $cookie): array {
    return ['account'=>$user['id'] ?? null, 'expires'=>$user['expires'] ?? null,
            'now'=>time(), 'csrf'=>csrf($cookie)];
}
function throttle(int $wait): never {
    header('Retry-After: '.max(1, $wait));
    fail('Please wait before trying again.', 429);
}
function field(string $name): string {
    return is_string($_POST[$name] ?? null) ? $_POST[$name] : '';
}
function noteKey(string $account, string $id): string {
    global $key;
    return hash_hmac('sha256', "note:$account:$id", $key, true);
}
function readNote(string $account, array $row): array {
    $raw = base64_decode($row['data'], true);
    $n = SODIUM_CRYPTO_SECRETBOX_NONCEBYTES;
    $data = sodium_crypto_secretbox_open(substr($raw, $n), substr($raw, 0, $n),
                                         noteKey($account, $row['id']));
    if ($data === false) fail('Unable to open this file.', 503);
    return explode("\0", $data, 2);
}
function sweep(): void {
    sql('DELETE FROM accounts WHERE expires <= ?', time());
    sql('DELETE FROM budgets WHERE until_time <= ?', time());
}
set_exception_handler(function (Throwable $e): never {
    if (PHP_SAPI === 'cli') {
        fwrite(STDERR, "Demo state operation failed.\n");
        exit(1);
    }
    http_response_code(503);
    header('Content-Type: application/json');
    exit('{"error":"Demo temporarily unavailable."}');
});
$dir = getenv('TINYC_DEMO_STATE') ?: '/run/tinyc-demo/state';
if (realpath($dir) !== $dir || (fileperms($dir) & 0777) !== 0700) throw new RuntimeException();
$db = new PDO('sqlite:'.$dir.'/demo.db', null, null, [PDO::ATTR_TIMEOUT=>2, PDO::ATTR_ERRMODE=>PDO::ERRMODE_EXCEPTION]);
$db->exec('PRAGMA foreign_keys=ON; PRAGMA secure_delete=ON; PRAGMA temp_store=MEMORY; PRAGMA max_page_count=32768');
if (PHP_SAPI === 'cli') {
    if (($argv[1] ?? '') === 'init') {
        if (!file_exists("$dir/key") && file_put_contents("$dir/key", random_bytes(32)) !== 32)
            throw new RuntimeException();
        $db->exec('CREATE TABLE IF NOT EXISTS accounts(
            id TEXT PRIMARY KEY, secret TEXT NOT NULL, session TEXT UNIQUE,
            expires INTEGER NOT NULL, failures INTEGER DEFAULT 0, last_fail INTEGER DEFAULT 0);
            CREATE TABLE IF NOT EXISTS files(
            id TEXT PRIMARY KEY, owner TEXT NOT NULL REFERENCES accounts(id) ON DELETE CASCADE,
            data TEXT NOT NULL, size INTEGER NOT NULL, created INTEGER NOT NULL);
            CREATE INDEX IF NOT EXISTS files_owner ON files(owner);
            CREATE TABLE IF NOT EXISTS budgets(kind TEXT PRIMARY KEY, hits INTEGER, until_time INTEGER)');
    }
    sweep();
    exit;
}
$key = file_get_contents("$dir/key");
if (strlen($key) !== 32) throw new RuntimeException();
$db->beginTransaction();
sweep(); // Obtain the write lock before checking quotas or rotating sessions.
$cookie = $_COOKIE[COOKIE] ?? '';
$post = $_SERVER['REQUEST_METHOD'] === 'POST';
if (!preg_match('/\A[a-f0-9]{64}\z/', $cookie)) {
    if ($post) fail('Refresh the page first.', 403);
    $cookie = freshCookie();
}
if ($post && !hash_equals(csrf($cookie), field('csrf'))) fail('Refresh the page first.', 403);
$now = time();
$user = sql('SELECT id,expires FROM accounts WHERE session=? AND expires>?', digest($cookie), $now)->fetch(PDO::FETCH_ASSOC) ?: null;
$action = field('action');
if ($_SERVER['SCRIPT_NAME'] === '/demo/api/session') {
    if (!$post) send(state($user, $cookie));
    if ($action === 'logout' || $action === 'erase') {
        if ($user) sql($action === 'erase' ? 'DELETE FROM accounts WHERE id=?' :
                       'UPDATE accounts SET session=NULL WHERE id=?', $user['id']);
        send(state(null, freshCookie()));
    }
    if ($user) fail('Sign out before switching accounts.');
    if ($action === 'create') {
        if (sql('SELECT count(*) FROM accounts')->fetchColumn() >= CAPACITY) throttle(60);
        sql("INSERT INTO budgets VALUES ('create',1,?) ON CONFLICT(kind) DO UPDATE SET hits=hits+1", $now+60);
        $budget = sql("SELECT * FROM budgets WHERE kind='create'")->fetch();
        if ($budget['hits'] > 20) throttle($budget['until_time'] - $now);
        $id = bin2hex(random_bytes(6));
        $code = $id.'-'.bin2hex(random_bytes(16));
        $cookie = freshCookie();
        sql('INSERT INTO accounts(id,secret,session,expires) VALUES (?,?,?,?)',
            $id, digest($code), digest($cookie), $now+TTL);
        send(state(['id'=>$id, 'expires'=>$now+TTL], $cookie) + ['code'=>$code]);
    }
    if ($action !== 'login') fail('Unknown action.');
    $code = trim(field('code'));
    if (!preg_match('/\A[0-9a-f]{12}-[0-9a-f]{32}\z/', $code)) fail('Invalid or expired code.', 403);
    $user = sql('SELECT * FROM accounts WHERE id=? AND expires>?', substr($code, 0, 12), $now)->fetch(PDO::FETCH_ASSOC);
    if (!$user) fail('Invalid or expired code.', 403);
    $recent = $user['last_fail'] + 60 > $now;
    if ($recent && $user['failures'] >= 5) throttle($user['last_fail'] + 60 - $now);
    if (!hash_equals($user['secret'], digest($code))) {
        sql('UPDATE accounts SET failures=?,last_fail=? WHERE id=?',
            $recent ? $user['failures'] + 1 : 1, $now, $user['id']);
        fail('Invalid or expired code.', 403);
    }
    $cookie = freshCookie();
    sql('UPDATE accounts SET session=?,failures=0,last_fail=0 WHERE id=?', digest($cookie), $user['id']);
    send(state($user, $cookie));
}
if ($_SERVER['SCRIPT_NAME'] !== '/demo/api/files') fail('Not found.', 404);
if (!$user) fail('Sign in again or create a new demo account.', 403);
$owner = $user['id'];
if (!$post && !isset($_GET['id'])) {
    $list = [];
    foreach (sql('SELECT * FROM files WHERE owner=? ORDER BY created DESC', $owner) as $row) {
        [$name] = readNote($owner, $row);
        $list[] = ['id'=>$row['id'], 'name'=>$name, 'bytes'=>$row['size']];
    }
    send(['files'=>$list]);
}
if ($post && $action === 'upload') {
    if (sql('SELECT count(*) FROM files WHERE owner=?', $owner)->fetchColumn() >= MAX_FILES)
        fail('Eight files saved. Delete one first.', 422);
    $f = $_FILES['note'] ?? [];
    if (($f['error'] ?? null) !== UPLOAD_ERR_OK || $f['size'] < 1 || $f['size'] > MAX_BYTES ||
        !is_uploaded_file($f['tmp_name'])) fail('Choose a text file up to 64 KiB.', 422);
    $text = file_get_contents($f['tmp_name']);
    if ($text === false || !preg_match('//u', $text) || str_contains($text, "\0"))
        fail('Only UTF-8 text is supported.', 422);
    $name = preg_match('/\A[A-Za-z0-9][A-Za-z0-9 _.()-]{0,75}\.txt\z/i', $f['name']) ? $f['name'] : 'note.txt';
    $id = bin2hex(random_bytes(16));
    $nonce = random_bytes(SODIUM_CRYPTO_SECRETBOX_NONCEBYTES);
    $data = $nonce.sodium_crypto_secretbox($name."\0".$text, $nonce, noteKey($owner, $id));
    sql('INSERT INTO files VALUES (?,?,?,?,?)', $id, $owner, base64_encode($data), strlen($text), $now);
    send(['id'=>$id, 'name'=>$name, 'bytes'=>strlen($text)]);
}
$id = $post ? field('id') : $_GET['id'];
if (!is_string($id) || !preg_match('/\A[0-9a-f]{32}\z/', $id)) fail('Invalid ID.');
$row = sql('SELECT * FROM files WHERE owner=? AND id=?', $owner, $id)->fetch(PDO::FETCH_ASSOC);
if (!$row) fail('File not found.', 404);
if (!$post) {
    [$name, $text] = readNote($owner, $row);
    header('Content-Type: text/plain; charset=UTF-8');
    $db->commit();
    exit($text);
}
if ($action !== 'delete') fail('Unknown action.');
sql('DELETE FROM files WHERE owner=? AND id=?', $owner, $id);
send(['deleted'=>true]);
