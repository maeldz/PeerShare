#!/usr/bin/env bash
# Linux, root (mounts a loop device) — builds PeerShare.exfat, the home-screen tile ShadowMount+
# installs. A deeplink app (applicationCategoryType 65536): selecting it opens deeplinkUri in the
# browser, so eboot.bin is only a placeholder. Then run: python3 tools/tile/gen_tile_image.py
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
out="${1:-$here/PeerShare.exfat}"
[ "$(id -u)" = 0 ] || { echo "error: run with sudo (mounts the image)" >&2; exit 1; }
work=$(mktemp -d); mnt=$(mktemp -d)
trap 'umount "$mnt" 2>/dev/null || true; rmdir "$mnt"; rm -rf "$work"' EXIT
mkdir -p "$work/sce_sys"
cp "$here/sce_sys/param.json" "$here/sce_sys/icon0.png" "$work/sce_sys/"
printf '\x7fELF' > "$work/eboot.bin"
rm -f "$out"; truncate -s 8M "$out"
mkfs.exfat -L PEERSHARE -c 64K "$out" >/dev/null
mount -o loop -t exfat "$out" "$mnt"
cp -r "$work/." "$mnt/"; sync; umount "$mnt"
echo "wrote $out"
