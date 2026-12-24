#!/usr/bin/env bash
set -euo pipefail

REPO="neiltheblue/bionic_nickelhook"
MOUNT_POINT="/media/${USER}/KOBOeReader"
RELEASE_URL="https://github.com/${REPO}/releases/latest/download"

echo "==> Checking for connected Kobo at ${MOUNT_POINT}..."
if [ ! -d "${MOUNT_POINT}/.kobo" ]; then
    echo "Error: Kobo not found at ${MOUNT_POINT}."
    echo "Please connect your Kobo via USB and tap 'Connect' on the screen."
    exit 1
fi

TMP_DIR=$(mktemp -d)
trap 'rm -rf "${TMP_DIR}"' EXIT

echo "==> Downloading latest release assets from ${REPO}..."
curl -fsSL "${RELEASE_URL}/Kobo.tgz" -o "${TMP_DIR}/Kobo.tgz"
curl -fsSL "${RELEASE_URL}/toggle.sh" -o "${TMP_DIR}/toggle.sh"

echo "==> Installing Kobo.tgz..."
cp "${TMP_DIR}/Kobo.tgz" "${MOUNT_POINT}/.kobo/Kobo.tgz"

echo "==> Installing NickelMenu toggle script..."
mkdir -p "${MOUNT_POINT}/.adds/bionickobo/backups"
cp "${TMP_DIR}/toggle.sh" "${MOUNT_POINT}/.adds/bionickobo/toggle.sh"
chmod +x "${MOUNT_POINT}/.adds/bionickobo/toggle.sh"

NM_CONFIG="${MOUNT_POINT}/.adds/nm/config"
if [ -d "${MOUNT_POINT}/.adds/nm" ]; then
    touch "${NM_CONFIG}"
    grep -ivE 'Bionic Status|Bionic Toggle' "${NM_CONFIG}" > "${TMP_DIR}/nm_config.tmp" || true
    cat << 'NMEOF' >> "${TMP_DIR}/nm_config.tmp"
menu_item :main :Bionic Status :cmd_output :1000 :/bin/sh /mnt/onboard/.adds/bionickobo/toggle.sh status
menu_item :main :Bionic Toggle (On/Off) :cmd_output :1500 :/bin/sh /mnt/onboard/.adds/bionickobo/toggle.sh
NMEOF
    mv "${TMP_DIR}/nm_config.tmp" "${NM_CONFIG}"
    echo "==> NickelMenu items updated."
else
    echo "==> Note: NickelMenu (.adds/nm) not found; skipping menu setup."
fi

echo "==> Syncing and unmounting Kobo..."
sync
DEV_SOURCE=$(findmnt -nr -o SOURCE "${MOUNT_POINT}" || true)
if [ -n "${DEV_SOURCE}" ]; then
    udisksctl unmount -b "${DEV_SOURCE}"
fi

echo "==> Done! Unplug your Kobo to complete installation."
