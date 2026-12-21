#!/bin/sh
# crabc-docker.sh CORPUS: build the crabc-rs test binaries in the pinned
# Alpine image (see crabc-build.sh). The host must be aarch64.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
. "$here/pins.sh"
C=$1
owner="$(id -u):$(id -g)"
docker run --rm -v "$C:$C" -v "$here:/scripts:ro" "$ALPINE_IMAGE" \
    sh /scripts/crabc-build.sh "$C" "$owner"
