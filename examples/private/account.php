<?php
// Single-account integration example. Keep this script and its state outside public/.
declare(strict_types=1);
ini_set('display_errors', '0');
ini_set('session.use_strict_mode', '1');
ini_set('session.use_only_cookies', '1');
ini_set('session.use_trans_sid', '0');
session_name('__Host-TinyC');
session_set_cookie_params(['secure'=>true, 'httponly'=>true, 'samesite'=>'Strict', 'path'=>'/']);
header('Content-Type: text/html; charset=UTF-8');

function reject(int $code = 403): never {
    http_response_code($code);
    exit('Request declined.');
}
function redirectHome(): never {
    header('Location: /account', true, 303);
    exit;
}
function logout(): never {
    $_SESSION = [];
    session_destroy();
    setcookie('__Host-TinyC', '', ['expires'=>1, 'secure'=>true, 'httponly'=>true,
                                 'samesite'=>'Strict', 'path'=>'/']);
    redirectHome();
}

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
    if ($action === 'login' && !isset($_SESSION['login'])) {
        $hash = getenv('TINYC_PASSWORD_HASH');
        $password = $_POST['password'] ?? '';
        if (!$hash || !is_string($password) || strlen($password) > 256 ||
            !password_verify($password, $hash)) reject();
        if (!session_regenerate_id(true)) reject();
        $_SESSION = ['login'=>$now, 'last'=>$now, 'csrf'=>bin2hex(random_bytes(32))];
        redirectHome();
    }
    if (!isset($_SESSION['login'])) reject();
    if ($action === 'logout') logout();
    if ($action !== 'upload') reject(400);

    // Validate text in the worker's temporary directory. Do not persist or serve uploads.
    $file = $_FILES['note'] ?? [];
    if (($file['error'] ?? null) !== UPLOAD_ERR_OK || $file['size'] > 131072 ||
        !is_uploaded_file($file['tmp_name'])) reject(422);
    $text = file_get_contents($file['tmp_name']);
    if ($text === false || !preg_match('//u', $text) || str_contains($text, "\0")) reject(422);
    $_SESSION['bytes'] = strlen($text);
    redirectHome();
}
?>
<!doctype html>
<html lang="en"><meta charset="utf-8"><title>Account</title>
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
<button>Check file</button>
</form>
<form method="post" action="/account">
<input type="hidden" name="csrf" value="<?= $_SESSION['csrf'] ?>">
<button name="action" value="logout">Sign out</button>
</form>
<?php endif; ?>
</html>
