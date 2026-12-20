#!/bin/sh
# Tests the Files over Wi-Fi daemon: CLI lifecycle, PIN and cookie auth,
# traversal and symlink guards, streaming multipart uploads with cleanup,
# collision and overwrite rules, mkdir/rename/delete, library rescan, the
# inactivity shutdown (and that status never resets it), and QR encoding.
set -eu
ROOT=$(CDPATH='' cd -- "$(dirname -- "$0")/../.." && pwd)
WORK=$(mktemp -d)
BIN="$WORK/fileserver"
SERVER_PID=""
cleanup() {
    [ -n "$SERVER_PID" ] && kill "$SERVER_PID" 2>/dev/null || true
    [ -x "$BIN" ] && "$BIN" stop >/dev/null 2>&1 || true
    rm -rf "$WORK"
}
trap cleanup EXIT HUP INT TERM

PY=${PYTHON:-python3}
fail() {
    echo "fileserver: $1" >&2
    [ -f "$WORK/server.log" ] && tail -40 "$WORK/server.log" >&2
    exit 1
}

mkdir -p "$WORK/run" "$WORK/us/linux" "$WORK/us/documents" "$WORK/us/notes"
printf '# keep this comment\nport=0\nbind=127.0.0.1\nidle_seconds=120\nmax_upload_mb=1\nmax_files=2\npin_required=1\n' \
    > "$WORK/us/linux/fileserver.conf"
printf '123456\n' > "$WORK/us/linux/fileserver.pin"
chmod 600 "$WORK/us/linux/fileserver.pin"
# An orphan staging file must be swept when the server starts.
printf 'orphan' > "$WORK/us/documents/.inkwell-part-deadbeef"

$PY "$ROOT/src/fileserver/embed.py" "$WORK/web.c" "$ROOT/src/fileserver/web"
CFLAGS="-std=gnu11 -O1 -g -Wall -Wno-unused-function -fno-omit-frame-pointer -fsanitize=address,undefined -DFILESERVER_TEST_HOOKS"
# shellcheck disable=SC2086
${CC:-cc} $CFLAGS \
    -DFS_RUNTIME_DIR="\"$WORK/run\"" -DFS_PERSIST_DIR="\"$WORK/us/linux\"" \
    -DFS_USERSTORE="\"$WORK/us\"" -DFS_PROTECTED_DIR="\"$WORK/us/linux\"" \
    -DFS_DOCS_DIR="\"$WORK/us/documents\"" -DFS_NOTES_DIR="\"$WORK/us/notes\"" \
    -I"$ROOT/src/fileserver" "$ROOT/src/fileserver/"*.c "$WORK/web.c" -o "$BIN"
# shellcheck disable=SC2086
${CC:-cc} $CFLAGS -I"$ROOT/src/fileserver" \
    "$ROOT/src/test/fileserver_qr.c" "$ROOT/src/fileserver/qr.c" -o "$WORK/qrcheck"
ASAN_OPTIONS=detect_leaks=1 "$WORK/qrcheck" || fail "QR encoder check failed"

wait_for_socket() {
    i=0
    while [ $i -lt 200 ]; do
        [ -S "$WORK/run/fileserver.sock" ] && return 0
        sleep 0.05
        i=$((i + 1))
    done
    return 1
}
wait_for_no_socket() {
    i=0
    while [ $i -lt 200 ]; do
        [ ! -e "$WORK/run/fileserver.sock" ] && return 0
        sleep 0.05
        i=$((i + 1))
    done
    return 1
}
clean_log() {
    if grep -Eq 'AddressSanitizer|LeakSanitizer|runtime error|SUMMARY: UndefinedBehaviorSanitizer' "$WORK/server.log" 2>/dev/null; then
        fail "sanitizer report in server log"
    fi
}

start_fg() {
    : > "$WORK/server.log"
    "$BIN" --foreground >>"$WORK/server.log" 2>&1 &
    SERVER_PID=$!
    wait_for_socket || fail "server did not open its control socket"
}
stop_fg() {
    "$BIN" stop >/dev/null || fail "stop failed"
    wait "$SERVER_PID" || fail "foreground server exited with an error"
    SERVER_PID=""
    wait_for_no_socket || fail "control socket was left behind"
    clean_log
}

expect() {
    want=$1; method=$2; url=$3; shift 3
    code=$(curl -sS -o "$WORK/resp" -w '%{http_code}' -X "$method" "$@" "$url") || fail "curl failed for $method $url"
    [ "$code" = "$want" ] || fail "expected HTTP $want, got $code for $method $url: $(head -c 300 "$WORK/resp")"
}
apost() {
    path=$1; data=$2
    expect 200 POST "$BASE$path" -H "X-Inkwell-Pin: $PIN" -H "Content-Type: application/json" -d "$data"
}
port_and_status() {
    "$BIN" status --json > "$WORK/status.json" || fail "status failed"
    PORT=$($PY -c 'import json,sys; print(json.load(open(sys.argv[1]))["port"])' "$WORK/status.json")
    [ "$PORT" -gt 0 ] || fail "status did not report a port"
    BASE="http://127.0.0.1:$PORT"
}

# ---- functional phase ------------------------------------------------------
start_fg
[ ! -e "$WORK/us/documents/.inkwell-part-deadbeef" ] || fail "orphan staging file was not swept"
port_and_status
PIN=123456
$PY - "$WORK/status.json" <<'PY' || fail "bad running status"
import json, sys
d = json.load(open(sys.argv[1]))
assert d["state"] == "running", d
assert d["pin"] == "123456" and d["pin_required"] is True, d
assert d["url"] == f"http://127.0.0.1:{d['port']}", d
assert d["roots"] == ["documents", "notes"], d
assert d["max_upload_mb"] == 1 and d["max_files"] == 2, d
assert d["library"]["files"] == 0, d
assert 0 < d["remaining_s"] <= d["idle_s"], d
PY
"$BIN" status > "$WORK/human.txt" || fail "human status failed"
grep -q '^url: http://127.0.0.1:' "$WORK/human.txt" || fail "human status has no URL"
grep -q '^pin: 123456 (required)' "$WORK/human.txt" || fail "human status has no PIN"
grep -q '^library: 0 books' "$WORK/human.txt" || fail "human status does not show library"
[ "$("$BIN" url)" = "$BASE" ] || fail "url command mismatch"

# Static web assets are reachable without a PIN and use no CDN.
expect 200 GET "$BASE/"
grep -q 'Inkwell Files' "$WORK/resp" || fail "index.html missing"
grep -Eq 'https?://' "$WORK/resp" && fail "index.html refers to an external URL"
expect 200 GET "$BASE/app.js"
grep -q 'Inkwell Files' "$WORK/resp" || fail "app.js missing"
grep -Eq 'https?://' "$WORK/resp" && fail "app.js refers to an external URL"
expect 200 GET "$BASE/style.css"
grep -Eq 'https?://|@import' "$WORK/resp" && fail "style.css refers to an external URL"
expect 404 GET "$BASE/nope"

# Authentication: header, JSON login cookie and form login.
expect 401 GET "$BASE/api/files?path="
expect 401 GET "$BASE/api/files?path=" -H "X-Inkwell-Pin: 000000"
code=$(curl -sS -o "$WORK/resp" -D "$WORK/hdr" -w '%{http_code}' -H 'Content-Type: application/json' \
    -d '{"pin":"123456"}' "$BASE/api/login") || fail "login curl failed"
[ "$code" = 200 ] || fail "valid login failed with $code"
grep -qi '^Set-Cookie: inkwell_session=.*HttpOnly' "$WORK/hdr" || fail "login cookie is not HttpOnly"
$PY - "$WORK/hdr" <<'PY' || fail "session cookie is not a 256-bit random token"
import re, sys
h = open(sys.argv[1], 'r', errors='replace').read()
m = re.search(r'(?im)^Set-Cookie:\s*inkwell_session=([0-9a-f]+);', h)
assert m, h
assert len(m.group(1)) == 64, m.group(1)
PY
code=$(curl -sS -o "$WORK/resp" -w '%{http_code}' -H 'Content-Type: application/json' \
    -d '{"pin":"000000"}' "$BASE/api/login") || fail "wrong login curl failed"
[ "$code" = 401 ] || fail "wrong PIN login returned $code"
expect 400 POST "$BASE/api/login" -H 'Content-Type: application/json' -d '{}'
expect 405 GET "$BASE/api/login"
curl -sS -c "$WORK/jar" -H 'Content-Type: application/x-www-form-urlencoded' -d 'pin=123456' \
    "$BASE/api/login" -o /dev/null || fail "form login failed"
expect 200 GET "$BASE/api/files?path=documents" -b "$WORK/jar"
expect 401 GET "$BASE/api/files?path=documents" -b "inkwell_session=bad"

# Listing roots and folders.
expect 200 GET "$BASE/api/files?path=" -H "X-Inkwell-Pin: $PIN"
$PY - "$WORK/resp" <<'PY' || fail "root listing is wrong"
import json, sys
d = json.load(open(sys.argv[1]))
assert d["path"] == "", d
assert [e["name"] for e in d["entries"]] == ["documents", "notes"], d
assert [e["type"] for e in d["entries"]] == ["root", "root"], d
assert d["free_bytes"] > 0 and d["total_bytes"] > 0, d
assert d["library"]["files"] == 0 and d["library"]["state"] == "ready", d
assert ".epub" in d["library"]["supported_ext"], d
PY
expect 200 GET "$BASE/api/files?path=documents" -H "X-Inkwell-Pin: $PIN"
$PY - "$WORK/resp" <<'PY' || fail "documents listing is wrong"
import json, sys
d = json.load(open(sys.argv[1]))
assert d["path"] == "documents" and d["entries"] == [], d
PY

# Path traversal, absolute paths and invalid names are refused.
for bad in 'documents/../linux' 'documents/%2e%2e/linux' 'documents/..%2flinux' \
           '..' '%2e%2e' 'linux' '/mnt/us/linux' 'documents%5c..%5clinux' \
           'documents//x' 'documents/./x' 'documents/%00' 'notes/../../etc'; do
    code=$(curl -sS -o "$WORK/resp" -w '%{http_code}' -H "X-Inkwell-Pin: $PIN" \
        "$BASE/api/files?path=$bad") || fail "curl failed for traversal $bad"
    [ "$code" = 400 ] || [ "$code" = 404 ] || fail "path $bad returned $code"
done
expect 400 GET "$BASE/api/files?path=documents/%zz" -H "X-Inkwell-Pin: $PIN"
expect 404 GET "$BASE/api/files?path=documents/missing" -H "X-Inkwell-Pin: $PIN"

# mkdir rules.
apost /api/mkdir '{"path":"documents/Books"}'
[ -d "$WORK/us/documents/Books" ] || fail "mkdir did not create folder"
expect 409 POST "$BASE/api/mkdir" -H "X-Inkwell-Pin: $PIN" -H 'Content-Type: application/json' \
    -d '{"path":"documents/Books"}'
for bad in 'documents/bad/../x' 'documents/.hidden' 'documents/evil:name' 'documents' 'documents/a\\b' ''; do
    code=$(curl -sS -o "$WORK/resp" -w '%{http_code}' -H "X-Inkwell-Pin: $PIN" \
        -H 'Content-Type: application/json' -d "{\"path\":\"$bad\"}" "$BASE/api/mkdir") || fail "mkdir curl failed"
    [ "$code" = 400 ] || fail "bad mkdir '$bad' returned $code"
done
apost /api/mkdir '{"path":"notes/Sub Folder"}'

# Uploads: strict MIME type, form path field, multiple files, traversal filename, cleanup.
expect 415 POST "$BASE/api/upload?path=documents" -H "X-Inkwell-Pin: $PIN" \
    -H 'Content-Type: multipart/form-data-bogus; boundary=----x' --data-binary '------x--'
expect 415 POST "$BASE/api/upload?path=documents" -H "X-Inkwell-Pin: $PIN" \
    -H 'Content-Type: multipart/form-datax; boundary=----x' --data-binary '------x--'
printf 'hello world' > "$WORK/hello.txt"
printf 'picture' > "$WORK/pic.jpg"
printf 'book data' > "$WORK/book.epub"
expect 200 POST "$BASE/api/upload" -H "X-Inkwell-Pin: $PIN" \
    -F 'path=documents/Books' \
    -F "files=@$WORK/hello.txt;filename=hello.txt" \
    -F "files=@$WORK/pic.jpg;filename=pic.jpg"
$PY - "$WORK/resp" <<'PY' || fail "upload response is wrong"
import json, sys
d = json.load(open(sys.argv[1]))
assert d["path"] == "documents/Books", d
assert [u["name"] for u in d["uploaded"]] == ["hello.txt", "pic.jpg"], d
assert d["uploaded"][0]["size"] == 11 and d["uploaded"][1]["size"] == 7, d
PY
cmp "$WORK/hello.txt" "$WORK/us/documents/Books/hello.txt" || fail "hello.txt content differs"
cmp "$WORK/pic.jpg" "$WORK/us/documents/Books/pic.jpg" || fail "pic.jpg content differs"
if find "$WORK/us" -name '.inkwell-part-*' | grep -q .; then fail "staging file left after upload"; fi
# The library rescans after uploads (hello.txt is a Books text format).
expect 200 GET "$BASE/api/files?path=documents/Books" -H "X-Inkwell-Pin: $PIN"
$PY - "$WORK/resp" <<'PY' || fail "Books listing/library is wrong"
import json, sys
d = json.load(open(sys.argv[1]))
assert [e["name"] for e in d["entries"]] == ["hello.txt", "pic.jpg"], d
assert d["entries"][0]["supported"] is True and d["entries"][1]["supported"] is False, d
assert d["library"]["files"] == 1 and d["library"]["bytes"] == 11, d
assert d["library"]["scanned_at"] > 0, d
PY
expect 200 POST "$BASE/api/upload?path=documents" -H "X-Inkwell-Pin: $PIN" \
    -F "files=@$WORK/book.epub;filename=sample.epub"
expect 200 GET "$BASE/api/files?path=documents" -H "X-Inkwell-Pin: $PIN"
$PY - "$WORK/resp" <<'PY' || fail "library did not rescan after epub upload"
import json, sys
d = json.load(open(sys.argv[1]))
assert d["library"]["files"] == 2 and d["library"]["bytes"] == 20, d
PY

# A traversal in the multipart filename stays inside the destination folder.
expect 200 POST "$BASE/api/upload?path=documents" -H "X-Inkwell-Pin: $PIN" \
    -F "files=@$WORK/hello.txt;filename=../evil.txt"
grep -q '"name":"evil.txt"' "$WORK/resp" || fail "traversal filename was not reduced to its basename"
[ -f "$WORK/us/documents/evil.txt" ] || fail "evil.txt not in destination"
[ ! -e "$WORK/us/evil.txt" ] && [ ! -e "$WORK/evil.txt" ] || fail "upload escaped the destination"
expect 400 POST "$BASE/api/upload" -H "X-Inkwell-Pin: $PIN" \
    -F "files=@$WORK/hello.txt;filename=bad:name.txt" -F 'path=documents'
self=$(find "$WORK/us/documents" -maxdepth 1 -name '*bad*' -print)
[ -z "$self" ] || fail "invalid filename left a file"
if find "$WORK/us" -name '.inkwell-part-*' | grep -q .; then fail "staging file left after rejected upload"; fi

# Collision gets a suffix; overwrite replaces in place.
expect 200 POST "$BASE/api/upload?path=documents/Books" -H "X-Inkwell-Pin: $PIN" \
    -F "files=@$WORK/hello.txt;filename=hello.txt"
grep -q '"name":"hello (2).txt"' "$WORK/resp" || fail "collision did not get a suffix"
printf 'replacement' > "$WORK/hello.txt"
expect 200 POST "$BASE/api/upload?path=documents/Books&overwrite=1" -H "X-Inkwell-Pin: $PIN" \
    -F "files=@$WORK/hello.txt;filename=hello.txt"
grep -q '"name":"hello.txt"' "$WORK/resp" || fail "overwrite did not keep the name"
cmp "$WORK/hello.txt" "$WORK/us/documents/Books/hello.txt" || fail "overwrite did not replace content"
[ -f "$WORK/us/documents/Books/hello (2).txt" ] || fail "collision sibling disappeared"
# Form overwrite field works too.
printf 'form overwrite' > "$WORK/hello.txt"
expect 200 POST "$BASE/api/upload?path=documents/Books" -H "X-Inkwell-Pin: $PIN" \
    -F "files=@$WORK/hello.txt;filename=hello.txt" -F 'overwrite=1'
cmp "$WORK/hello.txt" "$WORK/us/documents/Books/hello.txt" || fail "form overwrite did not replace content"

# Limits: max two files per request and 1 MB per file.
printf 'a' > "$WORK/a.txt"; printf 'b' > "$WORK/b.txt"; printf 'c' > "$WORK/c.txt"
expect 413 POST "$BASE/api/upload?path=documents" -H "X-Inkwell-Pin: $PIN" \
    -F "files=@$WORK/a.txt;filename=many1.txt" -F "files=@$WORK/b.txt;filename=many2.txt" \
    -F "files=@$WORK/c.txt;filename=many3.txt"
[ ! -e "$WORK/us/documents/many1.txt" ] && [ ! -e "$WORK/us/documents/many2.txt" ] || fail "rejected upload left files"
dd if=/dev/zero of="$WORK/big.bin" bs=1024 count=1100 2>/dev/null
expect 413 POST "$BASE/api/upload?path=documents" -H "X-Inkwell-Pin: $PIN" \
    -F "files=@$WORK/big.bin;filename=big.bin"
[ ! -e "$WORK/us/documents/big.bin" ] || fail "oversize upload was kept"
if find "$WORK/us" -name '.inkwell-part-*' | grep -q .; then fail "staging file left after limits"; fi

# A connection dropped mid-upload cleans up its staging file.
$PY - "$PORT" "$PIN" <<'PY' || fail "truncated upload helper failed"
import socket, sys
port, pin = int(sys.argv[1]), sys.argv[2]
body = (b"------boundary\r\nContent-Disposition: form-data; name=\"files\"; filename=\"partial.txt\"\r\n"
        b"Content-Type: text/plain\r\n\r\nhello partial")
head = (f"POST /api/upload?path=documents HTTP/1.1\r\nHost: x\r\nX-Inkwell-Pin: {pin}\r\n"
        f"Content-Type: multipart/form-data; boundary=----boundary\r\n"
        f"Content-Length: {len(body) + 500}\r\n\r\n").encode()
s = socket.create_connection(("127.0.0.1", port))
s.sendall(head + body)
s.shutdown(socket.SHUT_WR)
try:
    s.recv(4096)
except OSError:
    pass
s.close()
PY
sleep 0.3
[ ! -e "$WORK/us/documents/partial.txt" ] || fail "truncated upload left final file"
if find "$WORK/us" -name '.inkwell-part-*' | grep -q .; then fail "truncated upload left staging file"; fi

# Rename: within a folder, collision, overwrite, folder rename, traversal.
expect 200 POST "$BASE/api/rename" -H "X-Inkwell-Pin: $PIN" -H 'Content-Type: application/json' \
    -d '{"from":"documents/Books/pic.jpg","to":"documents/Books/renamed.jpg"}'
[ -f "$WORK/us/documents/Books/renamed.jpg" ] && [ ! -e "$WORK/us/documents/Books/pic.jpg" ] || fail "rename failed"
expect 409 POST "$BASE/api/rename" -H "X-Inkwell-Pin: $PIN" -H 'Content-Type: application/json' \
    -d '{"from":"documents/Books/renamed.jpg","to":"documents/Books/hello.txt"}'
expect 200 POST "$BASE/api/rename" -H "X-Inkwell-Pin: $PIN" -H 'Content-Type: application/json' \
    -d '{"from":"documents/Books/renamed.jpg","to":"documents/Books/hello.txt","overwrite":true}'
cmp "$WORK/pic.jpg" "$WORK/us/documents/Books/hello.txt" || fail "rename overwrite did not replace"
[ ! -e "$WORK/us/documents/Books/renamed.jpg" ] || fail "rename left source"
expect 400 POST "$BASE/api/rename" -H "X-Inkwell-Pin: $PIN" -H 'Content-Type: application/json' \
    -d '{"from":"documents/../linux/fileserver.pin","to":"documents/x"}'
expect 400 POST "$BASE/api/rename" -H "X-Inkwell-Pin: $PIN" -H 'Content-Type: application/json' \
    -d '{"from":"documents","to":"notes/documents"}'
expect 200 POST "$BASE/api/rename" -H "X-Inkwell-Pin: $PIN" -H 'Content-Type: application/json' \
    -d '{"from":"documents/Books","to":"documents/Library"}'
[ -d "$WORK/us/documents/Library" ] || fail "folder rename failed"

# Symlinks are hidden and never followed, renamed, deleted or overwritten.
ln -s "$WORK/us/linux" "$WORK/us/documents/linkdir"
ln -s "$WORK/us/linux/fileserver.conf" "$WORK/us/documents/linkfile"
expect 200 GET "$BASE/api/files?path=documents" -H "X-Inkwell-Pin: $PIN"
grep -q 'linkdir\|linkfile' "$WORK/resp" && fail "symlink is listed"
expect 404 GET "$BASE/api/files?path=documents/linkdir" -H "X-Inkwell-Pin: $PIN"
expect 403 POST "$BASE/api/rename" -H "X-Inkwell-Pin: $PIN" -H 'Content-Type: application/json' \
    -d '{"from":"documents/linkfile","to":"documents/moved"}'
expect 403 POST "$BASE/api/delete" -H "X-Inkwell-Pin: $PIN" -H 'Content-Type: application/json' \
    -d '{"path":"documents/linkfile","confirm":true}'
expect 403 POST "$BASE/api/upload?path=documents&overwrite=1" -H "X-Inkwell-Pin: $PIN" \
    -F "files=@$WORK/a.txt;filename=linkfile"
[ -L "$WORK/us/documents/linkfile" ] || fail "symlink was changed"
expect 403 POST "$BASE/api/rename" -H "X-Inkwell-Pin: $PIN" -H 'Content-Type: application/json' \
    -d '{"from":"documents/evil.txt","to":"documents/linkfile","overwrite":true}'
[ -f "$WORK/us/documents/evil.txt" ] || fail "symlink destination accepted"

# Delete: confirmations, non-empty folders, library rescan.
expect 200 POST "$BASE/api/delete" -H "X-Inkwell-Pin: $PIN" -H 'Content-Type: application/json' \
    -d '{"path":"documents/evil.txt","confirm":true}'
expect 200 POST "$BASE/api/delete" -H "X-Inkwell-Pin: $PIN" -H 'Content-Type: application/json' \
    -d '{"path":"documents/Library/hello (2).txt","confirm":true}'
apost /api/mkdir '{"path":"documents/Gone"}'
expect 200 POST "$BASE/api/upload?path=documents/Gone" -H "X-Inkwell-Pin: $PIN" \
    -F "files=@$WORK/a.txt;filename=a.txt"
expect 409 POST "$BASE/api/delete" -H "X-Inkwell-Pin: $PIN" -H 'Content-Type: application/json' \
    -d '{"path":"documents/Gone"}'
expect 400 POST "$BASE/api/delete" -H "X-Inkwell-Pin: $PIN" -H 'Content-Type: application/json' \
    -d '{"path":"documents/Gone","recursive":true}'
expect 200 POST "$BASE/api/delete" -H "X-Inkwell-Pin: $PIN" -H 'Content-Type: application/json' \
    -d '{"path":"documents/Gone","recursive":true,"confirm":true}'
[ ! -e "$WORK/us/documents/Gone" ] || fail "recursive delete failed"
expect 400 POST "$BASE/api/delete" -H "X-Inkwell-Pin: $PIN" -H 'Content-Type: application/json' \
    -d '{"path":"documents","confirm":true}'
expect 404 POST "$BASE/api/delete" -H "X-Inkwell-Pin: $PIN" -H 'Content-Type: application/json' \
    -d '{"path":"documents/missing","confirm":true}'
expect 200 POST "$BASE/api/delete" -H "X-Inkwell-Pin: $PIN" -H 'Content-Type: application/json' \
    -d '{"path":"documents/sample.epub","confirm":true}'
expect 200 GET "$BASE/api/files?path=documents" -H "X-Inkwell-Pin: $PIN"
$PY - "$WORK/resp" <<'PY' || fail "library did not rescan after delete"
import json, sys
d = json.load(open(sys.argv[1]))
assert d["library"]["files"] == 1 and d["library"]["bytes"] == 7, d
PY
rm -f "$WORK/us/documents/linkdir" "$WORK/us/documents/linkfile"

# QR CLI for the running server's URL.
"$BIN" qr > "$WORK/qr.txt" || fail "qr command failed"
head -n 1 "$WORK/qr.txt" | grep -q '^ *$' || fail "QR has no quiet zone"
cmp -s "$WORK/qr.txt" "$WORK/qr.txt" || fail "qr output missing"
grep -q '##' "$WORK/qr.txt" || fail "QR has no dark modules"
status_before=$(wc -l < "$WORK/qr.txt")
[ "$status_before" -ge 29 ] || fail "QR output is too short"
longurl=$(printf 'a%.0s' $(seq 1 107))
if "$BIN" qr "http://$longurl" >/dev/null 2>&1; then fail "oversized QR URL accepted"; fi

stop_fg

# ---- inactivity timeout ----------------------------------------------------
printf '# keep this comment\nport=0\nbind=127.0.0.1\nidle_seconds=3\nmax_upload_mb=1\nmax_files=2\npin_required=1\n' \
    > "$WORK/us/linux/fileserver.conf"
start_fg
port_and_status
PIN=123456
expect 200 GET "$BASE/api/files?path=" -H "X-Inkwell-Pin: $PIN"   # reset
expect 200 GET "$BASE/api/files?path=" -H "X-Inkwell-Pin: $PIN"
sleep 1
"$BIN" status --json > "$WORK/s1.json" || fail "status failed while running"
$PY -c 'import json,sys; d=json.load(open(sys.argv[1])); assert 0 < d["remaining_s"] <= 2, d' "$WORK/s1.json" \
    || fail "remaining time did not count down"
# Status calls alone must not reset the timer.
for i in 1 2 3; do "$BIN" status --json > "$WORK/s2.json" || fail "status failed"; done
$PY -c 'import json,sys; d=json.load(open(sys.argv[1])); assert d["remaining_s"] <= 2, d' "$WORK/s2.json" \
    || fail "status reset the inactivity timer"
# Rejected and invalid requests must not reset it either, even when they
# carry a request body or a valid PIN.
expect 401 GET "$BASE/api/files?path="
expect 401 POST "$BASE/api/login" -H 'Content-Type: application/json' -d '{"pin":"000000"}'
expect 401 POST "$BASE/api/upload?path=documents" -F "files=@$WORK/a.txt;filename=x.txt"
# The static shell is reachable without a PIN, but must not keep the server awake.
expect 200 GET "$BASE/"
expect 200 GET "$BASE/app.js"
expect 200 GET "$BASE/style.css"
expect 404 GET "$BASE/api/nope" -H "X-Inkwell-Pin: $PIN"
"$BIN" status --json > "$WORK/s3.json" || fail "status failed"
$PY -c 'import json,sys; d=json.load(open(sys.argv[1])); assert d["remaining_s"] <= 2, d' "$WORK/s3.json" \
    || fail "rejected request reset the inactivity timer"
# A valid request does reset it.
expect 200 GET "$BASE/api/files?path=" -H "X-Inkwell-Pin: $PIN"
"$BIN" status --json > "$WORK/s4.json" || fail "status failed"
$PY -c 'import json,sys; d=json.load(open(sys.argv[1])); assert d["remaining_s"] >= 2, d' "$WORK/s4.json" \
    || fail "valid request did not reset the inactivity timer"
i=0
while [ $i -lt 100 ] && kill -0 "$SERVER_PID" 2>/dev/null; do sleep 0.1; i=$((i + 1)); done
if kill -0 "$SERVER_PID" 2>/dev/null; then fail "server did not stop after inactivity"; fi
wait "$SERVER_PID" || fail "inactivity shutdown exited with an error"
SERVER_PID=""
clean_log
[ ! -e "$WORK/run/fileserver.sock" ] || fail "socket left after inactivity shutdown"
if "$BIN" status --json > "$WORK/s5.json"; then fail "status still reports running after timeout"; fi
grep -q '"state":"stopped"' "$WORK/s5.json" || fail "stopped status JSON is wrong"

# ---- start, stop, PIN commands --------------------------------------------
printf '# keep this comment\nport=0\nbind=127.0.0.1\nidle_seconds=120\nmax_upload_mb=1\nmax_files=2\npin_required=1\n' \
    > "$WORK/us/linux/fileserver.conf"
"$BIN" start > "$WORK/start.txt" || fail "start failed"
wait_for_socket || fail "start did not create socket"
"$BIN" start | grep -q '^state: running' || fail "second start failed"
grep -q '^# keep this comment' "$WORK/us/linux/fileserver.conf" || fail "comment lost"
"$BIN" stop >/dev/null || fail "stop failed"
wait_for_no_socket || fail "stop left socket behind"
if "$BIN" status >/dev/null 2>&1; then fail "status is successful while stopped"; fi

"$BIN" pin off >/dev/null || fail "pin off failed"
grep -q '^pin_required=0' "$WORK/us/linux/fileserver.conf" || fail "pin off not saved"
grep -q '^# keep this comment' "$WORK/us/linux/fileserver.conf" || fail "comment lost by pin off"
"$BIN" pin random > "$WORK/newpin.txt" || fail "pin random failed"
NEWPIN=$(tr -d '\r\n' < "$WORK/newpin.txt")
[ "$NEWPIN" != "123456" ] || fail "random PIN repeated the old one"
[ ${#NEWPIN} -eq 6 ] || fail "random PIN is not six digits"
case "$NEWPIN" in *[!0-9]*) fail "random PIN is not numeric" ;; esac
"$BIN" pin 654321 >/dev/null || fail "pin set failed"
[ "$("$BIN" pin)" = "654321" ] || fail "pin command did not print saved PIN"
[ "$(cat "$WORK/us/linux/fileserver.pin")" = "654321" ] || fail "PIN file not updated"
if "$BIN" pin 12345 >/dev/null 2>&1; then fail "short PIN accepted"; fi
if "$BIN" pin abcdef >/dev/null 2>&1; then fail "non-numeric PIN accepted"; fi
"$BIN" pin off >/dev/null || fail "pin off failed again"
start_fg
port_and_status
PIN=654321
expect 200 GET "$BASE/api/files?path="
"$BIN" status --json > "$WORK/status.json" || fail "status failed with PIN off"
grep -q '"pin_required":false' "$WORK/status.json" || fail "status does not show PIN off"
"$BIN" stop >/dev/null || fail "stop failed"
wait "$SERVER_PID" || fail "server exited with an error"
SERVER_PID=""
wait_for_no_socket || fail "socket left behind"
clean_log
"$BIN" pin 654321 >/dev/null || fail "pin re-enable failed"
start_fg
port_and_status
expect 200 GET "$BASE/api/files?path=" -H "X-Inkwell-Pin: 654321"
expect 401 GET "$BASE/api/files?path=" -H "X-Inkwell-Pin: 123456"
stop_fg

# ---- PIN brute-force throttling (parallel login attempts) ------------------
printf '# keep this comment\nport=0\nbind=127.0.0.1\nidle_seconds=120\nmax_upload_mb=1\nmax_files=2\npin_required=1\n' \
    > "$WORK/us/linux/fileserver.conf"
PIN=654321
start_fg
port_and_status
$PY - "$PORT" <<'PY' || fail "parallel wrong PIN attempts were not rate-limited"
import socket, sys, threading
port = int(sys.argv[1])
barrier = threading.Barrier(8)
results = [None] * 8
def attempt(i):
    body = b'{"pin":"000000"}'
    req = (f"POST /api/login HTTP/1.1\r\nHost: x\r\nConnection: close\r\n"
           f"Content-Type: application/json\r\nContent-Length: {len(body)}\r\n\r\n").encode() + body
    barrier.wait()
    s = socket.create_connection(("127.0.0.1", port), timeout=15)
    s.sendall(req)
    data = b""
    while b"\r\n" not in data:
        chunk = s.recv(1024)
        if not chunk:
            break
        data += chunk
    s.close()
    results[i] = int(data.split()[1])
threads = [threading.Thread(target=attempt, args=(i,)) for i in range(8)]
for t in threads:
    t.start()
for t in threads:
    t.join()
assert sorted(results) == [401] * 5 + [429] * 3, results
PY
expect 429 POST "$BASE/api/login" -H 'Content-Type: application/json' -d '{"pin":"654321"}'
expect 429 GET "$BASE/api/files?path=" -H "X-Inkwell-Pin: 654321"
stop_fg

# ---- free-space refusal ----------------------------------------------------
printf '# keep this comment\nport=0\nbind=127.0.0.1\nidle_seconds=120\nmax_upload_mb=1\nmax_files=2\npin_required=1\n' \
    > "$WORK/us/linux/fileserver.conf"
export FILESERVER_TEST_USABLE_BYTES=2097152
start_fg
unset FILESERVER_TEST_USABLE_BYTES
port_and_status
$PY - "$PORT" "$PIN" <<'PY' || fail "upload larger than free space did not return 507"
import socket, sys
port, pin = int(sys.argv[1]), sys.argv[2]
head = (f"POST /api/upload?path=documents HTTP/1.1\r\nHost: x\r\nX-Inkwell-Pin: {pin}\r\n"
        f"Content-Type: multipart/form-data; boundary=testboundary\r\nContent-Length: 2500000\r\n\r\n").encode()
part = (b"--testboundary\r\nContent-Disposition: form-data; name=\"files\"; filename=\"too-big.bin\"\r\n"
        b"Content-Type: application/octet-stream\r\n\r\n")
s = socket.create_connection(("127.0.0.1", port), timeout=15)
s.sendall(head + part)
resp = b""
while b"\r\n" not in resp:
    chunk = s.recv(1024)
    if not chunk:
        break
    resp += chunk
s.close()
assert len(resp.split()) >= 2 and int(resp.split()[1]) == 507, resp[:200]
PY
[ ! -e "$WORK/us/documents/too-big.bin" ] || fail "507 upload left a file"
if find "$WORK/us" -name '.inkwell-part-*' | grep -q .; then fail "507 upload left a staging file"; fi
stop_fg

# ---- root confinement ------------------------------------------------------
printf '# keep this comment\nport=0\nbind=127.0.0.1\nidle_seconds=120\nmax_upload_mb=1\nmax_files=2\npin_required=1\nroot.bad=%s\n' \
    "$WORK/us/linux" > "$WORK/us/linux/fileserver.conf"
if "$BIN" --foreground > "$WORK/bad.log" 2>&1; then fail "root inside linux/ was accepted"; fi
grep -q 'not allowed' "$WORK/bad.log" || fail "rejected root gave no explanation"
printf 'port=0\nbind=127.0.0.1\nroot.bad=/etc\n' > "$WORK/us/linux/fileserver.conf"
if "$BIN" --foreground > "$WORK/bad.log" 2>&1; then fail "root outside the userstore was accepted"; fi
grep -q 'not allowed' "$WORK/bad.log" || fail "outside root gave no explanation"

echo "fileserver: ok"
