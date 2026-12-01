#!/usr/bin/env bash
# Run a command inside the MayOS development container.
#
#   scripts/dev.sh make            # build
#   scripts/dev.sh make run        # boot in QEMU (curses display)
#   scripts/dev.sh make test       # headless boot test
#   scripts/dev.sh                 # interactive shell
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
IMAGE="${MAYOS_IMAGE:-mayos-dev}"

docker build --quiet --platform linux/amd64 -t "$IMAGE" "$ROOT" >/dev/null

TTY_FLAGS=()
if [ -t 0 ] && [ -t 1 ]; then
    TTY_FLAGS=(-it)
fi

if [ $# -eq 0 ]; then
    set -- bash
fi

# ${arr[@]+...} keeps bash 3.2 (macOS) happy when the array is empty under set -u.
exec docker run --rm ${TTY_FLAGS[@]+"${TTY_FLAGS[@]}"} \
    --platform linux/amd64 \
    -v "$ROOT":/mayos -w /mayos \
    "$IMAGE" "$@"
