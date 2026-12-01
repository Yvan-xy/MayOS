#!/usr/bin/env bash
# Run a command inside the MayOS development container.
#
#   scripts/dev.sh make            # build
#   scripts/dev.sh make run        # boot in QEMU (curses display)
#   scripts/dev.sh make test       # headless boot test
#   scripts/dev.sh                 # interactive shell
#   scripts/dev.sh --stop          # remove the container
#
# One long-running container per checkout is reused for every command
# (docker exec), so commands don't pay for creating a container. It is
# recreated automatically when the Dockerfile changes.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
IMAGE="${MAYOS_IMAGE:-mayos-dev}"
# Name the container after the checkout path, so two checkouts never share one.
CONTAINER="${MAYOS_CONTAINER:-mayos-dev-$(printf '%s' "$ROOT" | cksum | cut -d' ' -f1)}"

if [ "${1:-}" = "--stop" ]; then
    if docker inspect "$CONTAINER" >/dev/null 2>&1; then
        docker rm -f "$CONTAINER" >/dev/null
        echo "removed $CONTAINER"
    else
        echo "$CONTAINER does not exist"
    fi
    exit 0
fi

# Cheap when nothing changed: every layer comes from the cache.
docker build --quiet --platform linux/amd64 -t "$IMAGE" "$ROOT" >/dev/null
image_id="$(docker image inspect -f '{{.Id}}' "$IMAGE")"

container_image="$(docker inspect -f '{{.Image}}' "$CONTAINER" 2>/dev/null || true)"
if [ -n "$container_image" ] && [ "$container_image" != "$image_id" ]; then
    echo "dev.sh: image changed, recreating $CONTAINER" >&2
    docker rm -f "$CONTAINER" >/dev/null
    container_image=""
fi

if [ -z "$container_image" ]; then
    docker run -d --init --name "$CONTAINER" \
        --platform linux/amd64 \
        -v "$ROOT":/mayos -w /mayos \
        "$IMAGE" sleep infinity >/dev/null
elif [ "$(docker inspect -f '{{.State.Running}}' "$CONTAINER")" != "true" ]; then
    docker start "$CONTAINER" >/dev/null
fi

TTY_FLAGS=()
if [ -t 0 ] && [ -t 1 ]; then
    TTY_FLAGS=(-it -e "TERM=${TERM:-xterm}")
fi

if [ $# -eq 0 ]; then
    set -- bash
fi

# ${arr[@]+...} keeps bash 3.2 (macOS) happy when the array is empty under set -u.
exec docker exec ${TTY_FLAGS[@]+"${TTY_FLAGS[@]}"} -w /mayos "$CONTAINER" "$@"
