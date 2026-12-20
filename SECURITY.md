# Security policy and threat model

Inkwell is a personal Linux userspace for jailbroken Kindle Paperwhite 3/4
devices. It is designed for a **trusted local network** around the Kindle,
not for exposure to the public internet. This document states what the
security controls do, what they do not protect against, and how to report a
problem.

## Reporting a vulnerability

Please report security issues privately through GitHub's **Security advisories**
for this repository (Security → Report a vulnerability), not in a public issue
with exploit details. Include the affected edition (`common`/`pw4`), Kindle
model and firmware, a minimal reproduction, and the logs or files involved.
For ordinary bugs and hardware reports use the issue templates; a hardware
report form is in `.github/ISSUE_TEMPLATE/`.

## Assets and trust boundaries

- **The Kindle and its userstore drive.** Anyone with physical access to the
  unlocked device or the USB drive can read the userstore, including books,
  notes, Wi-Fi settings and `linux/` state. The optional passcode only gates
  the Inkwell UI; it is not disk encryption and does not lock the stock Kindle
  UI, USB storage or SSH.
- **The local network.** The Kindle's HTTP Files server, Dashboard fetches and
  SSH listen on Wi-Fi/USB interfaces. Treat every device on that network as
  able to reach those ports unless the access point isolates clients.
- **The computer running the Dashboard server.** Its token authorises actions
  on that computer, so keep the token and `dashboard.conf` private.
- **The Kindle root account.** Most UI apps run as root inside Inkwell, and
  `inkllm`/generated code run with the same privileges as the logged-in
  process. Local code execution is a convenience feature, not a sandbox
  against a malicious prompt or file.

## Files over Wi-Fi (`fileserver`)

- It starts only when the owner taps **Start** in the Files app, listens on
  the configured bind address/port (all interfaces by default), and shuts
  down after inactivity or when leaving the screen.
- The web UI is embedded in the binary. It has no CDN, external CSS/JS or
  `http(s)://` references; `tools/check.sh lint` rejects external URLs in
  `src/fileserver/web`.
- Files are exposed through configured roots inside `/mnt/us`, excluding
  `/mnt/us/linux` and the userstore top level. Paths are validated and opened
  component-by-component with `openat(O_NOFOLLOW)`; symlinks are not listed,
  followed, renamed, overwritten or deleted. Uploads go to hidden staging
  files and are committed by rename.
- A successful login sets an `HttpOnly; SameSite=Strict` session cookie
  carrying a random 256-bit token generated at server start (old sessions are
  invalid after a restart/PIN change). API clients may send `X-Inkwell-Pin`.
  PIN comparison is constant-time.
- PIN attempts are throttled globally across forked workers: after five wrong
  PINs the server responds `429 Too Many Requests` and waits 5 s, then 15 s,
  then 60 s. A successful PIN clears the counter. This slows guessing; a weak
  6-digit PIN is still not strong authentication.
- The transport is plain HTTP: the PIN, session cookie and uploaded files can
  be observed by anyone who can sniff the local network. Use Files only on a
  trusted Wi-Fi network or over the USB link. Do not port-forward the server
  or expose it through a VPN to untrusted networks.
- Requests are bounded (header/body limits, configured `max_upload_mb`,
  `max_files`, FAT32 cap and a free-space check with a FAT32 safety margin).
  `Content-Type` and `Expect` headers are matched as structured MIME/token
  values rather than by substring. Chunked uploads are not supported.
- The control socket `/run/own/fileserver.sock` is mode 0600 and allows local
  status/stop/pin operations; anyone with shell access to the Kindle already
  has root-equivalent control.

## Dashboard server (`tools/dashboard-server.py`)

- The computer-side server requires `X-Inkwell-Token` on both `GET /kindle`
  and `POST /action/<id>` and compares it with `hmac.compare_digest`.
- The token is kept in `~/.config/inkwell/dashboard-token` (mode 0600) or
  supplied through `INKWELL_TOKEN`. Requests travel over plain HTTP, so use it
  only on a trusted LAN and do not expose the port to the internet.
- Actions run the configured argument list directly (no shell) with a 30 s
  timeout. A wrong token gets 403, an unknown path/action gets 404, and a
  missing executable or timeout is reported without running anything else.
  Anyone who has the token can run configured actions, so protect the token
  and review the `ACTIONS` list before starting the server.
- `dashboard-fetch` on the Kindle stores calendar/weather/server data in a
  local cache written atomically; it does not send your files anywhere except
  the configured calendar/server URLs and Open-Meteo for weather.

## SSH and passwords

- The main Dropbear server on ports **22 and 2222** accepts keys only, reading
  `linux/authorized_keys` from the userstore. It listens on every interface so
  a key works over Wi-Fi even when USB is down.
- **SSH over Wi-Fi** (`ssh-wifi`) runs a second Dropbear on port **2022** that
  accepts a password while the SSH app has it enabled. The password is stored
  only as a SHA-512 crypt hash in `linux/ssh-password`; saving no hash leaves
  root locked to keys. Anyone on the same network can try passwords, so use a
  long password or keys and turn the password off when not needed.
- The SSH app writes `/etc/shadow` from the saved hash and Dropbear makes host
  keys on first use. Release images ship without private SSH keys (`NO_KEYS=1`).
- Keeping SSH awake while sleeping is limited to two hours to avoid leaving
  the device reachable and draining the battery indefinitely. Suspend/wake
  events are logged in `linux/battery.log`.
- Old firmware, Dropbear and Alpine packages are the cryptographic boundary;
  keep the release image updated and do not expose port 22/2022/2024 to an
  untrusted network.

## Quill and local code execution

- Quill's models run locally through `inkllm`; chat text stays on the device.
- `quill --run` / `/run` writes the last fenced code block to
  `/tmp/quill-run.py` or `/tmp/quill-run.sh` and runs it with `python3` or
  `sh` in a dedicated process group. It applies a 30 s default timeout
  (`QUILL_RUN_TIMEOUT`), forwards Ctrl-C to the process group, and sets
  `RLIMIT_AS` (128 MiB) and `RLIMIT_FSIZE` (16 MiB) limits before `execvp`.
  Code that read a file via `/read` asks for confirmation unless `--yes` is
  passed.
- These limits reduce accidental damage but are **not** a security sandbox:
  generated Python or shell code still runs as root on the Kindle with access
  to the userstore, network and system configuration. Only run code you
  understand or trust and do not combine an untrusted file with `--yes`.
- The lock-screen passcode keeps someone from picking up and using the UI, but
  files remain readable over USB/SSH and the stock UI is not locked. Only a
  salted hash is stored in `linux/passcode`; wrong entries are rate-limited in
  software. If you forget the code, remove that file via the stock UI or SSH.

## Build and release supply chain

- `tools/fetch.sh` verifies downloaded `.apk` files against the `C:` checksum
  from the pinned `APKINDEX` files and verifies the indexes themselves against
  `tools/apkindex.sha256`. Refresh pins explicitly with
  `tools/fetch.sh --update-index`; docker/podman images and pinned CI actions
  are part of the build boundary.
- After `tools/fetch.sh` completes, `build-rootfs.sh` and `tools/release.sh`
  work offline and never fetch packages implicitly. Release zips are checked
  for required files, `timezone=UTC`, absence of `keys/`, and a valid
  `SHA256SUMS`.
- `tools/check.sh fast` and `tools/check.sh strict` run host tests under
  ASan/UBSan with GCC and Clang and reject compiler warnings, ShellCheck
  warnings and external URLs in embedded web assets. Passing host tests and a
  cross-build does not replace testing on physical PW3/PW4 hardware.
