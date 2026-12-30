#!/usr/bin/env bash
set -euo pipefail

# Build a bootable NTBridge OS installer ISO (or qcow2/raw disk image)
# from the OCI bootc image using quay.io/centos-bootc/bootc-image-builder.
#
# Usage:
#   ./os/scripts/build-iso.sh [image] [type] [outdir]
#   ./os/scripts/build-iso.sh ghcr.io/jakes1345/ntbridge-os:latest anaconda-iso ./build/os-output

IMAGE="${1:-ghcr.io/jakes1345/ntbridge-os:latest}"
TYPE="${2:-anaconda-iso}"
OUTDIR="${3:-$(pwd)/build/os-output}"

mkdir -p "$OUTDIR"

echo "Pulling bootc image into rootful Podman storage: $IMAGE"
sudo podman pull "$IMAGE"

echo "Building '$TYPE' into: $OUTDIR"
sudo podman run --rm --privileged \
    --pull=newer \
    --security-opt label=type:unconfined_t \
    -v "${OUTDIR}:/output" \
    -v /var/lib/containers/storage:/var/lib/containers/storage \
    quay.io/centos-bootc/bootc-image-builder:latest \
    --type "$TYPE" \
    --rootfs btrfs \
    --local \
    --chown "$(id -u):$(id -g)" \
    "$IMAGE"

echo "Done! Artifacts in: $OUTDIR"
ls -lh "$OUTDIR"
