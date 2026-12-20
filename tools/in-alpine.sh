#!/bin/sh
# Runs a shell command from the repository root in an Alpine container with
# the build's tools, the Linux setup "Build it yourself" in the README
# describes. CI builds with it, and it works the same on any computer with
# Docker or Podman. Usage: tools/in-alpine.sh 'QUICK_ONLY=1 tools/fetch.sh && ./build-ui.sh'
# Set INKWELL_IMAGE to pick an image, or run tools/build-container.sh (or
# tools/in-alpine.sh --prepare-image) to build the cached local image with
# the linter and Node.js as well.
set -e
cd "$(dirname "$0")/.."
if [ "${1:-}" = "--prepare-image" ]; then
    exec tools/build-container.sh
fi
if [ $# -eq 0 ]; then
    echo "usage: tools/in-alpine.sh 'shell command'" >&2
    exit 2
fi
CMD=$1
if command -v docker >/dev/null 2>&1; then
    RUNNER=docker
elif command -v podman >/dev/null 2>&1; then
    RUNNER=podman
else
    echo "docker or podman is required" >&2
    exit 1
fi
IMAGE=${INKWELL_IMAGE:-}
if [ -z "$IMAGE" ]; then
    if "$RUNNER" image inspect localhost/inkwell-build:3.24 >/dev/null 2>&1; then
        IMAGE=localhost/inkwell-build:3.24
    else
        IMAGE=alpine:3.24
    fi
fi
# Rootless Podman on SELinux hosts needs the label disabled to bind-mount the
# checkout; Docker ignores the option, so only pass it to Podman.
set -- run --rm
[ "$RUNNER" = podman ] && set -- "$@" --security-opt label=disable
set -- "$@" -e GITHUB_REPOSITORY -v "$PWD:/src" -w /src
# A linked worktree's .git is a file pointing into the main repository's
# .git directory; mount that too at the same path so git works in the container.
if [ -f .git ]; then
    GIT_COMMON=$(git rev-parse --path-format=absolute --git-common-dir 2>/dev/null || true)
    if [ -n "$GIT_COMMON" ] && [ "$GIT_COMMON" != "$PWD/.git" ]; then
        set -- "$@" -v "$GIT_COMMON:$GIT_COMMON"
    fi
fi
exec "$RUNNER" "$@" "$IMAGE" sh -c \
    "export INKWELL_IN_CONTAINER=1
     if command -v clang >/dev/null 2>&1 && command -v shellcheck >/dev/null 2>&1 && command -v node >/dev/null 2>&1; then
         :
     else
         apk add -q --no-cache git linux-headers gcc compiler-rt clang llvm lld cmake samurai python3 e2fsprogs e2fsprogs-extra perl-utils curl zip binutils shellcheck nodejs
     fi
     $CMD"
