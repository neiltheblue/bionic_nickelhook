#!/usr/bin/env bash
set -euo pipefail

MOUNT_POINT="/media/$USER/KOBOeReader"
QT6_IMG="ghcr.io/nicoverbruggen""/kobuild:nickel-qt6"

echo "==> Cleaning and building Kobo.tgz with Qt 6 toolchain..."
docker run --rm --user "$(id -u):$(id -g)" \
  -e HOME=/tmp \
  -v "$PWD:/work" -w /work \
  "$QT6_IMG" \
  make CROSS_COMPILE=arm-kobo-linux-gnueabihf- PKG_CONFIG=arm-kobo-linux-gnueabihf-pkg-config NH_QT_MAJOR=6 clean all kobo

if [ ! -f "Kobo.tgz" ]; then
  echo "Error: Kobo.tgz was not generated."
  exit 1
fi

echo "==> Waiting for Kobo mount at $MOUNT_POINT (plug in USB and tap 'Connect')..."
while [ ! -d "$MOUNT_POINT/.kobo" ]; do
  sleep 1
done

echo "==> Copying Kobo.tgz to $MOUNT_POINT/.kobo/..."
cp Kobo.tgz "$MOUNT_POINT/.kobo/Kobo.tgz"
sync

echo "==> Unmounting $MOUNT_POINT..."
DEV=$(findmnt -nr -o SOURCE "$MOUNT_POINT")
udisksctl unmount -b "$DEV"

echo "==> Done! Unplug your Kobo to apply the update."
