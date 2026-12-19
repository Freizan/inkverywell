#!/bin/sh
# Builds the cached Alpine image tools/in-alpine.sh uses when it exists:
# localhost/inkwell-build:3.24 (override with INKWELL_IMAGE). Everything the
# cross-build, tools/check.sh and the linters need is baked in, so repeated
# commands skip apk add.
set -e
cd "$(dirname "$0")/.."
if command -v docker >/dev/null 2>&1; then
    RUNNER=docker
elif command -v podman >/dev/null 2>&1; then
    RUNNER=podman
else
    echo "docker or podman is required" >&2
    exit 1
fi
IMAGE=${INKWELL_IMAGE:-localhost/inkwell-build:3.24}
LABEL=""
[ "$RUNNER" = podman ] && LABEL="--security-opt label=disable"
"$RUNNER" build $LABEL -t "$IMAGE" - <<'EOF'
FROM alpine:3.24
RUN apk add --no-cache \
    git linux-headers gcc compiler-rt clang llvm lld cmake samurai python3 e2fsprogs e2fsprogs-extra \
    perl-utils curl zip binutils shellcheck nodejs
WORKDIR /src
EOF
echo "built $IMAGE"
