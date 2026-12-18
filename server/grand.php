<?php
declare(strict_types=1);
require __DIR__ . '/db.php';

// Seaboard GRAND microSD recovery media — manifest + gated download.
// See RISE-GRAND.md ("microSD card recovery") and GRAND-RECOVERY.md.
//
//   GET  /grab/v1/grand                         -> manifest (public; file names, sizes, sha256, slots)
//   GET  /grab/v1/grand?action=manifest         -> same
//   POST /grab/v1/grand {action:"unlock",serial} -> validate serial, return download descriptors
//   GET  /grab/v1/grand?action=download&id=&serial= -> stream one image (HTTP Range supported)
//
// PHASE 1 (this file): ownership gate = a format-valid GRAND serial (SBG-…). This is a low-
// friction "prove the pipe" gate — the images are proprietary but have no resale value, and ROLI
// published this recovery to owners. PHASE 2 hardens it: short-lived signed URLs, a serial-plate
// photo-upload path for dead units, and maintainer approval. Do NOT treat Phase 1 as strong proof.
//
// The images themselves live OUTSIDE the web root, at $cfg['grandMediaDir']; they are never served
// from a public path, only streamed by the download action after the serial check.

// ---------------------------------------------------------------------------------------------
// Canonical manifest — the source of truth GRAB verifies downloads against. Sizes/hashes are the
// fixed release artifacts (seaboard-os-2.0.0); do not change without re-verifying the files.
// ---------------------------------------------------------------------------------------------
const GRAND_OS_VERSION = '2.0.0';
const GRAND_FILES = [
    'blue' => [
        'id'       => 'blue',
        'name'     => 'seaboard-os-2.0.0(Blue).data',
        'role'     => 'Sound package / sample data',
        'slot'     => 'SD1 (CN4, top)',
        'bytes'    => 3850371072,
        'sha256'   => '3b110dc67530241a53cff494d3b1c0f543a8c1dd74f5a9bb8c1bf21a81e0309f',
    ],
    'yellow' => [
        'id'       => 'yellow',
        'name'     => 'seaboard-os-2.0.0(Yellow).img',
        'role'     => 'Bootloader + OS',
        'slot'     => 'SD2 (CN11, bottom)',
        'bytes'    => 1786773504,
        'sha256'   => 'cc4eee1392a320b6778f29f6ca916c63a840aab57ce1d22dffcf8aeea9ecb0f4',
    ],
];

// ROLI's own repair/reprogramming PDFs, gated the same way as the images. These are Luminary
// property shown to verified owners through GRAB only (never a public path) — do not re-host.
// They live alongside the images in grandMediaDir. Served by the same download action.
const GRAND_DOCS = [
    'repair' => [
        'id'     => 'repair',
        'name'   => 'ROLI Seaboard GRAND repair procedure (main).pdf',
        'title'  => 'GRAND teardown & card-fitting repair guide',
        'bytes'  => 16019460,
        'sha256' => 'b014de23f841c35340984c32ee7772fdc6d2605504ea1e671fecb17b0be51b9f',
    ],
    'reprogram' => [
        'id'     => 'reprogram',
        'name'   => 'Reprogramming Seaboard GRAND microSD Cards.pdf',
        'title'  => 'Reprogramming the GRAND microSD cards',
        'bytes'  => 8696269,
        'sha256' => '5d66998f32707d418c44b83d4938533b4617d1fa5dfe68b0135918428b78818c',
    ],
];

const GRAND_DISCLAIMER =
    "These Seaboard GRAND recovery images and procedure are the property of Luminary ROLI Ltd, "
  . "published for owners to self-service discontinued GRAND hardware. Luminary ROLI no longer "
  . "provides support or spares for GRAND products and makes no guarantee this procedure will fix "
  . "your unit. By continuing you assume all risk and responsibility for the repair.";

/** GRAND serials read `SBG-…` (e.g. SBG-xxxxx-xxxxx; see RISE-GRAND.md 3A offset 14). Lenient
 *  format check only — the real gate arrives in Phase 2. Returns the normalised serial or ''. */
function grand_norm_serial(string $raw): string
{
    $s = strtoupper(preg_replace('/\s+/', '', $raw));
    return preg_match('/^SBG[A-Z0-9\-]{4,24}$/', $s) === 1 ? $s : '';
}

function grand_manifest(): array
{
    return [
        'product'    => 'Seaboard GRAND',
        'osVersion'  => GRAND_OS_VERSION,
        'minCardGiB' => 4,                 // either image writes to any >=4 GB microSD
        'writeOrder' => 'blue -> SD1 (top), yellow -> SD2 (bottom)',
        'disclaimer' => GRAND_DISCLAIMER,
        'files'      => array_values(array_map(static function (array $f): array {
            return [
                'id'     => $f['id'],
                'name'   => $f['name'],
                'role'   => $f['role'],
                'slot'   => $f['slot'],
                'bytes'  => $f['bytes'],
                'sha256' => $f['sha256'],
            ];
        }, GRAND_FILES)),
        'docs'       => array_values(array_map(static function (array $d): array {
            return [
                'id'     => $d['id'],
                'name'   => $d['name'],
                'title'  => $d['title'],
                'bytes'  => $d['bytes'],
                'sha256' => $d['sha256'],
            ];
        }, GRAND_DOCS)),
    ];
}

$method = $_SERVER['REQUEST_METHOD'] ?? 'GET';
$action = $_GET['action'] ?? ($method === 'GET' ? 'manifest' : '');

// ---------------------------------------------------------------------------------------------
// GET manifest (public)
// ---------------------------------------------------------------------------------------------
if ($method === 'GET' && $action === 'manifest') {
    grab_json(200, grand_manifest());
}

// ---------------------------------------------------------------------------------------------
// POST unlock — validate serial, return per-file download descriptors
// ---------------------------------------------------------------------------------------------
if ($method === 'POST') {
    grab_rate_limit();

    $raw  = file_get_contents('php://input', false, null, 0, 64 * 1024);
    $body = json_decode((string) $raw, true);
    if (!is_array($body) || ($body['action'] ?? '') !== 'unlock') {
        grab_json(400, ['error' => 'expected {action:"unlock", serial}']);
    }

    $serial = grand_norm_serial(grab_str($body['serial'] ?? '', 40));
    if ($serial === '') {
        grab_json(422, ['error' => 'not a recognisable GRAND serial (expected SBG-…)']);
    }

    $scheme = (!empty($_SERVER['HTTPS']) && $_SERVER['HTTPS'] !== 'off') ? 'https' : 'http';
    $host   = $_SERVER['HTTP_HOST'] ?? 'demix.me';
    $base   = $scheme . '://' . $host . rtrim((string) ($_SERVER['SCRIPT_NAME'] ?? '/grab/v1/grand'), '/');
    $files = [];
    foreach (GRAND_FILES as $f) {
        $files[] = [
            'id'          => $f['id'],
            'name'        => $f['name'],
            'role'        => $f['role'],
            'slot'        => $f['slot'],
            'bytes'       => $f['bytes'],
            'sha256'      => $f['sha256'],
            'downloadUrl' => $base . '?action=download&id=' . $f['id']
                                   . '&serial=' . rawurlencode($serial),
        ];
    }
    $docs = [];
    foreach (GRAND_DOCS as $d) {
        $docs[] = [
            'id'          => $d['id'],
            'name'        => $d['name'],
            'title'       => $d['title'],
            'bytes'       => $d['bytes'],
            'sha256'      => $d['sha256'],
            'downloadUrl' => $base . '?action=download&id=' . $d['id']
                                   . '&serial=' . rawurlencode($serial),
        ];
    }
    grab_json(200, [
        'ok'        => true,
        'osVersion' => GRAND_OS_VERSION,
        'files'     => $files,
        'docs'      => $docs,
    ]);
}

// ---------------------------------------------------------------------------------------------
// GET download — stream one image after re-validating the serial (HTTP Range supported)
// ---------------------------------------------------------------------------------------------
if ($method === 'GET' && $action === 'download') {
    $id = (string) ($_GET['id'] ?? '');
    $entry = GRAND_FILES[$id] ?? GRAND_DOCS[$id] ?? null;   // image OR gated PDF, by id
    if ($entry === null) {
        grab_json(404, ['error' => 'unknown download id']);
    }
    if (grand_norm_serial((string) ($_GET['serial'] ?? '')) === '') {
        grab_json(403, ['error' => 'ownership not verified']);
    }

    // Resolve the media dir. An explicit override wins — an array key grandMediaDir (standalone
    // config.php) OR a GRAND_MEDIA_DIR constant (a /private/config.php that define()s rather than
    // returns). If neither is set, self-resolve relative to this script's home the same way the
    // releases dir is anchored: grand.php lives at <home>/htdocs/grab/v1/, so dirname(__DIR__, 3)
    // is <home>. That avoids a hand-entered absolute path and the FTP-chroot confusion it invites
    // (FTP shows the dir as /private/grand-media, but PHP needs the real <home>/private/grand-media).
    $cfg = grab_config();
    $dir = (string) ($cfg['grandMediaDir'] ?? '');
    if ($dir === '' && defined('GRAND_MEDIA_DIR')) {
        $dir = (string) GRAND_MEDIA_DIR;
    }
    if ($dir === '') {
        $dir = dirname(__DIR__, 3) . '/private/grand-media'; // computed default (no config needed)
    }
    if (realpath($dir) === false || !is_dir($dir)) {
        error_log('grand.php: media dir not found: ' . $dir
            . ' (override with grandMediaDir / GRAND_MEDIA_DIR, or place the images at <home>/private/grand-media)');
        grab_json(503, ['error' => 'recovery media not available on this server']);
    }

    // Whitelisted filename only — never anything from the request.
    $path = rtrim($dir, '/\\') . DIRECTORY_SEPARATOR . $entry['name'];
    $real = realpath($path);
    // Confirm the resolved path is still inside the configured media dir.
    $dirReal = realpath($dir);
    if ($real === false || $dirReal === false || strpos($real, $dirReal) !== 0 || !is_file($real)) {
        error_log('grand.php: missing media file ' . $path);
        grab_json(503, ['error' => 'recovery image not found on server']);
    }

    grand_stream_file($real, $entry['name']);
    exit;
}

grab_json(405, ['error' => 'unsupported method/action']);

/** Stream a (large) file with single-range HTTP Range support, so a dropped 1.8–3.8 GB
 *  download can resume. Chunked read; no whole-file buffering. */
function grand_stream_file(string $path, string $downloadName): void
{
    $size = filesize($path);
    $fp   = fopen($path, 'rb');
    if ($fp === false || $size === false) {
        grab_json(500, ['error' => 'could not open image']);
    }

    @set_time_limit(0);
    while (ob_get_level() > 0) { ob_end_clean(); }

    $start = 0;
    $end   = $size - 1;
    $status = 200;

    $range = $_SERVER['HTTP_RANGE'] ?? '';
    if ($range !== '' && preg_match('/^bytes=(\d*)-(\d*)$/', $range, $m)) {
        if ($m[1] === '' && $m[2] !== '') {            // suffix: last N bytes
            $start = max(0, $size - (int) $m[2]);
        } else {
            $start = (int) $m[1];
            if ($m[2] !== '') { $end = (int) $m[2]; }
        }
        if ($start > $end || $start >= $size) {
            header('Content-Range: bytes */' . $size);
            grab_json(416, ['error' => 'range not satisfiable']);
        }
        $end = min($end, $size - 1);
        $status = 206;
    }

    $length = $end - $start + 1;

    http_response_code($status);
    header('Content-Type: application/octet-stream');
    header('Content-Disposition: attachment; filename="' . $downloadName . '"');
    header('Accept-Ranges: bytes');
    header('Content-Length: ' . $length);
    if ($status === 206) {
        header('Content-Range: bytes ' . $start . '-' . $end . '/' . $size);
    }

    fseek($fp, $start);
    $remaining = $length;
    $chunk = 1 << 20; // 1 MiB
    while ($remaining > 0 && !feof($fp)) {
        $read = fread($fp, (int) min($chunk, $remaining));
        if ($read === false) { break; }
        echo $read;
        flush();
        $remaining -= strlen($read);
    }
    fclose($fp);
}
