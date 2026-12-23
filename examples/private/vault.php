<?php
declare(strict_types=1);

// Dedicated local directory, never writable by other users. Keep the key elsewhere.
function vaultDir(): string {
    $dir = getenv('TINYC_VAULT_DIR');
    if (!$dir || $dir[0] !== '/' || realpath($dir) !== $dir || !is_dir($dir) ||
        (fileperms($dir) & 0777) !== 0700) reject(503);
    return $dir;
}

function vaultKey(): string {
    $hex = getenv('TINYC_VAULT_KEY');
    if (!function_exists('sodium_crypto_secretbox') || !$hex ||
        !preg_match('/\A[0-9a-fA-F]{64}\z/', $hex)) reject(503);
    return hex2bin($hex);
}

function locked(string $name, callable $work): mixed {
    $dir = vaultDir();
    $path = "$dir/$name.lock";
    if (is_link($path)) reject(503);
    $lock = fopen($path, 'c');
    if (!$lock || !flock($lock, LOCK_EX)) reject(503);
    try {
        clearstatcache();
        return $work($dir);
    } finally {
        flock($lock, LOCK_UN);
        fclose($lock);
    }
}

function commitFile(string $dir, string $name, string $data): void {
    $tmp = $dir . '/.' . bin2hex(random_bytes(16)) . '.tmp';
    $f = fopen($tmp, 'xb');
    if (!$f) reject(503);
    $ok = fwrite($f, $data) === strlen($data) && fflush($f) && fsync($f);
    fclose($f);
    if (!$ok || !rename($tmp, "$dir/$name")) {
        unlink($tmp);
        reject(503);
    }
}

// Reserve an attempt before doing password work. No IP, username or password is saved.
function checkLogin(string $hash, string $password): bool {
    return locked('login', function ($dir) use ($hash, $password) {
        $path = "$dir/attempts.json";
        $now = time();
        if (is_link($path)) reject(503);
        $times = file_exists($path) ? json_decode(file_get_contents($path), true) : [];
        if (!is_array($times) || count($times) > 5) reject(503);
        foreach ($times as $stamp) if (!is_int($stamp)) reject(503);
        if (count($times) === 5) {
            $wait = max($times) + 60 - $now;
            if ($wait > 0) {
                header('Retry-After: ' . min(60, $wait));
                reject(429);
            }
        }
        $times = array_values(array_filter($times, fn($t) => $t > $now - 60));
        $times[] = $now;
        commitFile($dir, 'attempts.json', json_encode($times));
        if (!password_verify($password, $hash)) return false;
        commitFile($dir, 'attempts.json', '[]');
        return true;
    });
}

function fileIndex(string $dir): array {
    $items = [];
    foreach (new DirectoryIterator($dir) as $entry) {
        if (!preg_match('/\A([a-f0-9]{32})\.box\z/', $entry->getFilename(), $m)) continue;
        if ($entry->isLink() || !$entry->isFile() || count($items) >= 64 ||
            ($entry->getPerms() & 0777) !== 0600) reject(503);
        $size = $entry->getSize() - 32 - SODIUM_CRYPTO_SECRETBOX_NONCEBYTES - SODIUM_CRYPTO_SECRETBOX_MACBYTES;
        if ($size < 1 || $size > 131072) reject(503);
        $items[] = ['id'=>$m[1], 'bytes'=>$size, 'created'=>$entry->getMTime()];
    }
    usort($items, fn($a, $b) => $b['created'] <=> $a['created']);
    return $items;
}

function saveNote(string $text): string {
    return locked('files', function ($dir) use ($text) {
        $items = fileIndex($dir);
        if (count($items) >= 64 || array_sum(array_column($items, 'bytes')) + strlen($text) > 4194304)
            reject(422);
        $id = bin2hex(random_bytes(16));
        if (file_exists("$dir/$id.box")) reject(503);
        $nonce = random_bytes(SODIUM_CRYPTO_SECRETBOX_NONCEBYTES);
        commitFile($dir, "$id.box", $nonce . sodium_crypto_secretbox($id . $text, $nonce, vaultKey()));
        return $id;
    });
}

function note(mixed $id, bool $delete = false): string {
    if (!is_string($id) || !preg_match('/\A[a-f0-9]{32}\z/', $id)) reject(400);
    return locked('files', function ($dir) use ($id, $delete) {
        if (!in_array($id, array_column(fileIndex($dir), 'id'), true)) reject(404);
        $path = "$dir/$id.box";
        $data = file_get_contents($path);
        if ($data === false) reject(503);
        $n = SODIUM_CRYPTO_SECRETBOX_NONCEBYTES;
        $clear = sodium_crypto_secretbox_open(substr($data, $n), substr($data, 0, $n), vaultKey());
        if ($clear === false || substr($clear, 0, 32) !== $id) reject(503);
        if ($delete && !unlink($path)) reject(503);
        return substr($clear, 32);
    });
}
