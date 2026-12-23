<?php
// Single-account integration example. Keep this script and its state outside public/.
declare(strict_types=1);
ini_set('display_errors', '0');
umask(0077);
require_once __DIR__ . '/vault.php';
$route = $_SERVER['SCRIPT_NAME'] ?? '';
$api = in_array($route, ['/api/session', '/api/files'], true);
ini_set('session.use_strict_mode', '1');
ini_set('session.use_only_cookies', '1');
ini_set('session.use_trans_sid', '0');
session_name('__Host-TinyC');
session_set_cookie_params(['secure'=>true, 'httponly'=>true, 'samesite'=>'Strict', 'path'=>'/']);
header('Content-Type: text/html; charset=UTF-8');

function result(array $data): never {
    header('Content-Type: application/json');
    exit(json_encode($data, JSON_THROW_ON_ERROR));
}
function reject(int $code = 403): never {
    global $api;
    http_response_code($code);
    if ($api) result(['error'=>$code]);
    if ($code === 429) exit('Too many attempts. Wait a minute before trying again.');
    exit('Request declined.');
}
function redirectHome(): never {
    header('Location: /account', true, 303);
    exit;
}
function logout(): never {
    global $api;
    $_SESSION = [];
    session_destroy();
    setcookie('__Host-TinyC', '', ['expires'=>1, 'secure'=>true, 'httponly'=>true,
                                 'samesite'=>'Strict', 'path'=>'/']);
    if ($api) result(['authenticated'=>false]);
    redirectHome();
}

vaultDir();
vaultKey();
if (!session_start()) reject();
$now = time();
if (isset($_SESSION['login'])) {
    if ($now - $_SESSION['login'] >= 28800 || $now - $_SESSION['last'] >= 900) logout();
    $_SESSION['last'] = $now;
}
$_SESSION['csrf'] ??= bin2hex(random_bytes(32));
if ($_SERVER['REQUEST_METHOD'] === 'POST') {
    if (!is_string($_POST['csrf'] ?? null) || !hash_equals($_SESSION['csrf'], $_POST['csrf'])) reject();
    $action = $_POST['action'] ?? '';
    if (($route === '/api/session' && !in_array($action, ['login', 'logout'], true)) ||
        ($route === '/api/files' && !in_array($action, ['upload', 'delete'], true))) reject(400);
    if ($action === 'login' && !isset($_SESSION['login'])) {
        $hash = getenv('TINYC_PASSWORD_HASH');
        $password = $_POST['password'] ?? '';
        if (!$hash || !is_string($password) || strlen($password) > 256 ||
            !checkLogin($hash, $password)) reject();
        if (!session_regenerate_id(true)) reject();
        $_SESSION = ['login'=>$now, 'last'=>$now, 'csrf'=>bin2hex(random_bytes(32))];
        if ($api) result(['authenticated'=>true, 'csrf'=>$_SESSION['csrf']]);
        redirectHome();
    }
    if (!isset($_SESSION['login'])) reject();
    if ($action === 'logout') logout();
    if ($action === 'delete') {
        note($_POST['id'] ?? null, true);
        if ($api) result(['deleted'=>true]);
        redirectHome();
    }
    if ($action !== 'upload') reject(400);

    // Ignore the browser filename and media type.
    $file = $_FILES['note'] ?? [];
    if (($file['error'] ?? null) !== UPLOAD_ERR_OK || $file['size'] > 131072 ||
        !is_uploaded_file($file['tmp_name'])) reject(422);
    $text = file_get_contents($file['tmp_name']);
    if ($text === false || !preg_match('//u', $text) || str_contains($text, "\0")) reject(422);
    if ($text === '') reject(422);
    $id = saveNote($text);
    if ($api) result(['id'=>$id, 'bytes'=>strlen($text)]);
    $_SESSION['bytes'] = strlen($text);
    redirectHome();
}
if ($route === '/api/session') result(['authenticated'=>isset($_SESSION['login']), 'csrf'=>$_SESSION['csrf']]);
if ($route === '/api/files' && !isset($_SESSION['login'])) reject();
if (isset($_SESSION['login']) && isset($_GET['id'])) {
    $text = note($_GET['id']);
    header('Content-Type: text/plain; charset=UTF-8');
    exit($text);
}
$items = isset($_SESSION['login']) ? locked('files', 'fileIndex') : [];
if ($route === '/api/files') result(['files'=>$items]);
?>
<!doctype html>
<html lang="en"><meta charset="utf-8"><meta name="viewport" content="width=device-width, initial-scale=1"><title>TinyC notes</title>
<h1>TinyC notes</h1>
<?php if (!isset($_SESSION['login'])): ?>
<form method="post" action="/account">
<input type="hidden" name="csrf" value="<?= $_SESSION['csrf'] ?>">
<input type="hidden" name="action" value="login">
<label>Password <input name="password" type="password" autocomplete="current-password" required></label>
<button>Sign in</button>
</form>
<?php else: ?>
<p>Signed in.</p>
<?php if (isset($_SESSION['bytes'])): ?>
<p>Accepted <?= (int)$_SESSION['bytes'] ?> bytes of text.</p>
<?php endif; ?>
<form method="post" enctype="multipart/form-data" action="/account">
<input type="hidden" name="csrf" value="<?= $_SESSION['csrf'] ?>">
<input type="hidden" name="action" value="upload">
<label>Text file <input type="file" name="note" accept="text/plain" required></label>
<button>Save encrypted note</button>
<p>UTF-8 text only, up to 128 KiB per file. 64 notes or 4 MiB total.</p>
</form>
<form method="post" action="/account">
<input type="hidden" name="csrf" value="<?= $_SESSION['csrf'] ?>">
<button name="action" value="logout">Sign out</button>
</form>
<h2>Saved notes</h2>
<?php if (!$items): ?><p>No notes yet.</p><?php endif; ?>
<?php foreach ($items as $item): ?>
<form method="post" action="/account">
<input type="hidden" name="csrf" value="<?= $_SESSION['csrf'] ?>">
<input type="hidden" name="id" value="<?= $item['id'] ?>">
<a href="/account?id=<?= $item['id'] ?>"><?= gmdate('Y-m-d H:i:s', $item['created']) ?> UTC &middot; <?= $item['bytes'] ?> bytes</a>
<button name="action" value="delete">Delete</button>
</form>
<?php endforeach; ?>
<p><a href="/api/files">Files API</a> &middot; <a href="/api/session">Session API</a></p>
<?php endif; ?>
</html>
