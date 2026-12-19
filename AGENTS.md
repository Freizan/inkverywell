# Working on Inkwell

Inkwell is a standalone Alpine Linux userspace for the jailbroken Kindle
Paperwhite 3 and Paperwhite 4. Most of the system is written in C and shipped
as static armv7 musl binaries; the host test suite runs the same headers on
the development machine.

## Commands

Run everything through `tools/check.sh` from the repository root:

| Command | What it checks |
| --- | --- |
| `tools/check.sh fast` | lint + strict compile + all host tests (the agent loop) |
| `tools/check.sh lint` | conflict markers, shell/Python/JS syntax, ShellCheck, offline web assets |
| `tools/check.sh strict` | `-Wall -Wextra -Werror -Wshadow -Wformat=2 -Wundef -Wstrict-prototypes -fsyntax-only` |
| `tools/check.sh test` | every `src/test/*.sh` under ASan and UBSan |
| `tools/check.sh package common` | cross-build and verify the zip for the common edition |
| `tools/check.sh package pw4` | cross-build and verify the zip for the PW4 edition |
| `tools/check.sh fuzz` | Clang libFuzzer run over the fileserver parsers |

When the host lacks `gcc`/`clang`/`shellcheck`/`node`/cross tools, the script
re-executes itself inside `tools/in-alpine.sh` (Docker or Podman, with
`--security-opt label=disable` for Podman). Build the cached image once with
`tools/build-container.sh` or `tools/in-alpine.sh --prepare-image` so commands
do not `apk add` every time. `INKWELL_IMAGE` overrides the image.

Other helpers:

- `tools/in-alpine.sh 'QUICK_ONLY=1 tools/fetch.sh && tools/release.sh 1.0.0'`
  runs a command in the Alpine build container.
- `tools/push.sh local:remote[:mode] ...` copies files to a running Kindle
  over SSH without rebuilding the image.
- `tools/shot.sh [name]` saves a PNG of the Kindle screen to `out/<name>.png`.

## Hard constraints

- **Target binaries:** all Kindle programs are static armv7 musl. Use
  `tools/kcc` (UI/games) and `tools/kcross` (CMake/llama.cpp) rather than the
  host compiler when building for the device.
- **PW3 vs PW4:** never assume one board's drivers or display behavior.
  `src/ui/board.h` detects the PW4 from `/proc/device-tree/compatible`
  (`imx6sll`) and reads release-only behavior from `/etc/own/pw4-release`;
  `src/ui/eink.h` switches the update struct, ioctl, waveform numbers and
  rotation/grayscale setup. Keep the common edition identical on PW3.
- **A2 and grey:** the panel stores 16 grey levels (top four bits). A2 only
  moves pixels between black and white and leaves grey pixels alone. Light
  A2 surfaces such as text fields use `0xF0` (level 15, treated as white);
  typed text is thresholded before an A2 frame. Do not reintroduce values
  like `0xEC` behind A2 text.
- **MuPDF helper:** Books talks to one persistent `mutool run render.js`
  process over a pseudo-terminal (`openpty`). Do not replace the PTY with a
  pipe: stdio buffers answers on a pipe until `mutool` exits. Keep the
  helper timeout/reopen behavior for damaged books.
- **Boot state machine:** `src/linux/boot.sh` changes `BOOT_OWN` to
  `BOOT_OWN.trying` before booting and `own-init` re-arms it only after the
  home screen has stayed up. `home`/`own-init` exit codes are part of the
  contract: `10` = stock UI once, `11` = reboot, `12` = power off,
  `13` = crash guard (home kept crashing; next boot stock). Never leave
  `alpine.img` mounted when handing back to Amazon's boot, and always go
  through `release()`/reboot rather than returning to stock in place.
- **Offline assets:** embedded web assets under `src/fileserver/web` must
  not contain external URLs (`http://` or `https://`). The Files app has no
  CDN or internet dependency; `tools/check.sh lint` enforces this.
- **Memory:** the Kindle has 512 MB of RAM and one usable core for `inkllm`.
  Models are sized for it (see `docs/architecture.md`); avoid copying large
  buffers or spawning helpers on hot UI paths.

## Truthfulness and validation

- Never claim a change was tested on a real Kindle when it was only validated
  by host tests or a cross-build. Say exactly which check ran and whether
  physical hardware was involved.
- Host tests use ASan/UBSan and must stay clean under both GCC and Clang in
  CI. Do not weaken tests, skip sanitizers or hide warnings to make a check
  pass; fix the code or the test expectation deliberately.
- Keep private notes in `AGENTS.local.md` (ignored); `AGENTS.md` is versioned.
- Architecture details live in `docs/architecture.md`.
