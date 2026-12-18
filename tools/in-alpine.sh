#!/bin/sh
# Runs a shell command from the repository root in an Alpine container with
# the build's tools, the Linux setup "Build it yourself" in the README
# describes. CI builds with it, and it works the same on any computer with
# Docker or Podman. Usage: tools/in-alpine.sh 'QUICK_ONLY=1 tools/fetch.sh && ./build-ui.sh'
set -e
cd "$(dirname "$0")/.."
if command -v docker >/dev/null 2>&1; then
    DOCKER=docker
elif command -v podman >/dev/null 2>&1; then
    DOCKER=podman
else
    echo "docker or podman is required" >&2
    exit 1
fi
IMAGE=${INKWELL_IMAGE:-}
if [ -z "$IMAGE" ]; then
    if "$DOCKER" image inspect localhost/inkwell-build:3.24 >/dev/null 2>&1; then
        IMAGE=localhost/inkwell-build:3.24
    else
        IMAGE=alpine:3.24
    fi
fi
LABEL=""
[ "$DOCKER" = podman ] && LABEL="--security-opt label=disable"
exec "$DOCKER" run --rm $LABEL -v "$PWD:/src" -w /src "$IMAGE" sh -c \
    "command -v clang >/dev/null 2>&1 || apk add -q --no-cache clang llvm lld cmake samurai python3 e2fsprogs e2fsprogs-extra perl-utils curl zip binutils; $1"
