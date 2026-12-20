#!/bin/sh
# Cross-compiles our own userspace programs (home screen, splash, tap) and the
# games into out/.
set -e
cd "$(dirname "$0")"
mkdir -p out
# A stack canary in every app: an overflow then stops the app instead of
# corrupting it (musl supports this in static builds).
HARDEN="-fstack-protector-strong"
UI="-Ithird_party/stb -Wno-unused-function -s $HARDEN"
for p in home lock splash wifi settings update notes sketch browser term chess arxiv sshapp dashboard library; do tools/kcc $UI -o out/$p src/ui/$p.c; done
# Books inflates compressed dictionaries with zlib's puff
tools/kcc $UI -Ithird_party/puff -o out/books src/ui/books.c third_party/puff/puff.c
# Files over Wi-Fi: the daemon embeds its web assets, and the screen draws QR codes with fileserver's encoder.
python3 src/fileserver/embed.py out/fileserver-web.c src/fileserver/web
tools/kcc $UI -Isrc/fileserver -o out/files src/ui/files.c src/fileserver/qr.c
tools/kcc -s $HARDEN -Isrc/fileserver -o out/fileserver src/fileserver/*.c out/fileserver-web.c
tools/kcc -s -o out/tap src/test/tap.c
tools/kcc $UI -o out/quill src/chat/quill.c
tools/kcc -s $HARDEN -o out/quill-code src/chat/quillcode.c
./build.sh >/dev/null
