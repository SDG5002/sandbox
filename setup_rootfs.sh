#!/bin/bash
# Downloads Alpine Linux "minirootfs" (~3 MB) into ./rootfs
# This folder becomes "/" for programs running inside the sandbox.
set -e

VERSION="3.20.3"
SHORT_VERSION="3.20"
ARCH="$(uname -m)"            # x86_64 or aarch64
URL="https://dl-cdn.alpinelinux.org/alpine/v${SHORT_VERSION}/releases/${ARCH}/alpine-minirootfs-${VERSION}-${ARCH}.tar.gz"

if [ -f rootfs/bin/busybox ]; then
    echo "rootfs already exists, nothing to do."
    exit 0
fi

echo "Downloading Alpine minirootfs for ${ARCH}..."
if command -v curl > /dev/null; then
    curl -fL -o alpine.tar.gz "$URL"
else
    wget -O alpine.tar.gz "$URL"
fi

mkdir -p rootfs
tar -xzf alpine.tar.gz -C rootfs
rm alpine.tar.gz
echo "Done. rootfs is ready."
