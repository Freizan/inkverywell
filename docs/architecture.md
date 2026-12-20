# Inkwell architecture reference

A short map of the moving parts and the contracts that are easy to break.
See `README.md` for the user-facing description and `AGENTS.md` for the
rules agents must follow.

## Boot sequence and recovery

1. The Kindle kernel starts Amazon's upstart. Amazon's hardware jobs run
   first: filesystems, kernel modules, display, touch and battery.
2. Amazon's userspace (lab126 services, X, the Java UI) waits for dbus.
   Inkwell's `/etc/upstart/ownlinux.conf` runs on `starting dbus` as a task,
   so dbus stays at "starting" while Inkwell is running.
3. That job only starts if `/mnt/base-us/linux/BOOT_OWN` exists. `boot.sh`
   copies itself to `/tmp` and immediately renames `BOOT_OWN` to
   `BOOT_OWN.trying`; a boot that hangs therefore leaves the flag renamed and
   the next boot is stock.
4. `boot.sh` loop-mounts `/mnt/base-us/linux/alpine.img` (ext3, Alpine 3.24
   armv7) at `/mnt/own`, checks the PW4 marker (`/etc/own/pw4-release`), binds
   `/dev`, `/dev/pts`, `/proc`, `/sys` and `/mnt/us`, swaps the USB driver
   for `g_ether`, loads the Wi-Fi driver and shows the boot splash. Holding
   the power button during the splash aborts to the stock UI and releases the
   image.
5. It chroots into `/mnt/own` and runs `/sbin/own-init`. `own-init` mounts
   tmpfs on `/tmp` and `/run`, prepares the userstore timezone/SSH key,
   registers the unpacked apk packages once, brings up USB networking and
   Wi-Fi/SSH/DNS in the background, refreshes the Dashboard, samples the
   battery every 10 minutes, switches the CPU governor to `ondemand`, and
   restarts `home` if it crashes.
6. After `home` has stayed up for 20 seconds, `own-init` renames
   `BOOT_OWN.trying` back to `BOOT_OWN`. `home` and `own-init` use exit codes
   as a control channel:
   - `10`: open the stock Kindle UI once (`STOCK_ONCE` for boot.sh)
   - `11`: reboot
   - `12`: power off
   - `13`: crash guard (five quick `home` exits; next boot is stock)
7. On exit, `own-init` stops the daemons and `boot.sh` calls `release()`,
   which kills processes in the mount namespace, unmounts everything inside
   `/mnt/own`, detaches loop devices still backing `alpine.img`, confirms it
   is unused, and only then reboots/powers off or returns to the stock UI.

Never leave `alpine.img` mounted while the stock USB drive is exposed: the
release path exists to prevent corruption.

## Image layout and editions

- `build-rootfs.sh` builds `out/alpine.img` from the Alpine minirootfs, the
  packages listed in `PKGS`, `src/rootfs/` overlay, and the compiled binaries.
- The userstore `/mnt/us/linux/` holds runtime state and configuration:
  `wifi.conf`, `timezone`, `passcode`, `passcode-grace`, `display.conf`,
  `reader/`, `models/`, `BOOT_OWN`, `battery.log` and installed releases.
- The common edition boots on PW3 and PW4 and detects the model at boot.
  The PW4 edition adds `/etc/own/pw4-release` and refuses to run on a
  non-PW4 board (returning to the stock UI rather than mixing drivers).

## Display, E Ink and input

- Panel: 1072x1448, 8 bpp framebuffer at `/dev/fb0`; apps draw into `fb`
  and call `refresh(x, y, w, h, waveform, full, wait)` from `src/ui/eink.h`.
- PW3 uses the Lab126 72-byte `mxcfb_update_data` with ioctl
  `MXCFB_SEND_UPDATE` (`0x4048462E`) and waveforms DU=1, GC16=2, A2=4,
  GL16=5.
- PW4 uses the 80-byte NXP-order `mxcfb_update_data_pw4` with ioctl
  `MXCFB_SEND_UPDATE_PW4` (`0x4050462E`). `wf_board()` translates waveforms:
  A2=6, GL16=3, partial GC16/GL16 becomes REAGL=4 (full mode), full updates
  stay GC16. The panel is mounted sideways, so PW4 sets `rotate=3` and
  `grayscale=1` (grayscale 2 inverts the panel).
- Measured refresh times: A2 about 190 ms (black/white only), DU about
  380 ms, GL16/GC16 around 660 ms (PW4 GC16 about 750 ms). Region size makes
  little difference.
- **0xF0 rule:** the panel keeps only 16 levels (top four bits). A2 leaves
  grey pixels unchanged, so an A2 text field must use `0xF0` (level 15,
  treated as white) and/or threshold pixels to black/white (`type_frame()`
  in `ui.h`). Do not put grey text backgrounds behind A2 frames.
- Partial/full refresh policy lives in `refresh()` and `flip()`:
  - common edition keeps the legacy page interval (8 PW3 / 6 PW4);
  - PW4 release (`advanced_display()`) weights partial updates by area,
    flashes at full-screen or app transitions, waits on the previous update
    before big updates to avoid dropped frames, and uses REAGL for grey text.
  `linux/display.conf` can override `full_refresh_pages`.
- Input: evdev. `input_open()` finds the multitouch device by ABS axis and
  power keys by name (`max77696-onkey` on PW3; `bd71827-power` and
  `snvs-powerkey` on PW4). Touch coordinates persist across apps in
  `/run/own/touch`. Events are queued (256 entries) because taps arrive in
  bursts during refreshes. Sleep is handled by `idle_hook` after 15 minutes;
  the sleep screen optionally delegates to `dashboard --sleep`.

## Quill and `inkllm` protocol

Quill's model runs in `/usr/local/bin/inkllm` (a small llama.cpp program),
one process per chat, over pipes. Models live in `/mnt/us/linux/models/`:

| Model | File | Params | Peak memory (measured) |
| --- | --- | --- | --- |
| Quick | `smollm2-135m-q4_0.gguf` | 135M | ~106 MB |
| Smart | `smollm2-360m-q4_0.gguf` | 360M | ~242 MB |
| Coder | `qwen2.5-coder-0.5b-q4_0.gguf` | 0.5B | ~365 MB |

The Kindle has 512 MB of RAM, so models fit one at a time. `inkllm` runs
one thread, uses an f32 KV cache (Cortex-A9 lacks hardware fp16), and caches
the tokenized system prompt to disk (`*.cache`) so new chats start quickly.
Defaults: `INKLLM_CTX=1024`, `INKLLM_MAX=240` tokens, `INKLLM_TEMP=0.55`
(quill-code overrides these per model).

Wire protocol over stdin/stdout (one line per message, `\n` and `\\` escaped
as `\\n` and `\\\\`):

```
in:  U <escaped message>   ask a question
     S                     stop the current answer
     R                     reset conversation to the cached prompt
out: READY                 once after the model and prompt are ready
     T <escaped piece>     one streamed token/piece
     ERR <message>         error text
     END                   end of the current answer
```

`quill` (GUI) and `quillcode` (terminal) both speak this protocol. They
restart or launch `inkllm` themselves; `quill` is also started with
`quill --run` in the terminal via `quill-code`.

## `render.js` / MuPDF protocol

`src/ui/mupdf_client.h` (used by `src/ui/books.c`) keeps a persistent
`mutool run render.js` helper. The child's stdout goes through a
pseudo-terminal (`openpty`) because MuPDF's stdio output is buffered on
pipes and would not arrive line by line. The protocol is line-based, fields
separated by tabs:

```
open <path> <w> <h> <em> [css file] -> ok <pages> <reflowable> <title> <author>
layout <w> <h> <em>                  -> ok <pages>        (reflowable only)
bounds <page>                       -> ok <w> <h>        (points)
render <page> <scale> <out.pgm>     -> ok <w> <h>        (grayscale PGM)
text <page>                         -> ok <first words>
words <page>                        -> w <line> <x0> <y0> <x1> <y1> <word> ... then ok
outline                             -> o <depth> <page> <title> ... then ok
errors                              -> err <message>
```

The helper loads a base CSS plus an optional reader style file, keeps the
document open between commands, and limits `words` to 1500 entries per page
and `outline` to 400 entries. `ask()` in `books.c` restarts the helper and
replays the last open/layout if it dies or times out (180 s per non-open
command; open/layout have no timeout because long EPUBs can take minutes on
the Kindle).

## Files over Wi-Fi (feature branch)

When `src/fileserver` is present, `out/fileserver` serves the embedded web
assets from `src/fileserver/web` (no external URLs), stores hashed state in
shared memory across forked workers, and exposes a local control socket for
`fileserver status|url|stop|qr|pin`. The `Files` screen starts/stops it and
shows the URL and QR code. See the README's "Files over Wi-Fi" section for
configuration and limits.

## Host tests

`src/test/*.sh` compile a C test against the same headers with the host
compiler and ASan/UBSan, using a scratch directory and mock device paths
(`FONT_DIR`, `POWER_STATE`, etc.). `mupdf_client.h` is tested with a stub
`mutool`, `comic_panels.h` with synthetic greyscale pages, and
`fuzz_fileserver.c` replays a deterministic parser corpus (also available as
a Clang libFuzzer run via `tools/check.sh fuzz`). They validate logic, not
the physical panel/drivers; hardware behavior still needs a Kindle report.
CI runs the suite with both GCC and Clang and cross-builds both editions.
