#!/usr/bin/env bash
set -euo pipefail

IMAGE="${1:-ghcr.io/your-user/ntbridge-os:latest}"
TYPE="${2:-iso}"
OUTDIR="${3:-./build/os-output}"

mkdir -p "$OUTDIR"

echo "Building bootable '$TYPE' from OCI image: $IMAGE"
echo "Output directory: $OUTDIR"

podman run --rm -it --privileged \
    --pull=newer \
    --security-opt label=type:unconfined_t \
    -v "${OUTDIR}:/output" \
    -v /var/lib/containers/storage:/var/lib/containers/storage \
    quay.io/centos-bootc/bootc-image-builder:latest \
    --type "$TYPE" \
    --rootfs btrfs \
    "$IMAGE"
