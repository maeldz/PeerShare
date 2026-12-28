#!/usr/bin/env bash
# macOS C++20 + Python 3 (with cryptography, for the catalog tool) — native engine and companion protocol regression tests.
set -euo pipefail
root=$(cd "$(dirname "$0")/.." && pwd)
out=$(mktemp -d /tmp/prospero-peer-tests.XXXXXX)
trap 'hdiutil detach -quiet "$out/mnt" 2>/dev/null || true; rm -rf "$out"' EXIT
mono="$root/source/third_party/monocypher"
cc -std=c99 -O1 -g -fsanitize=address,undefined -c "$mono/monocypher.c" -o "$out/monocypher.o"
cc -std=c99 -O1 -g -fsanitize=address,undefined -c "$mono/monocypher-ed25519.c" -o "$out/monocypher-ed25519.o"
c++ -std=c++20 -O1 -g -Wall -Wextra -Werror -Wno-deprecated-declarations -fsanitize=address,undefined -DPEER_HOST_TEST \
  -DPEER_TEST_DIR="\"$root/tests\"" \
  -I"$root/source/backend/include" "$root/tests/peer_transfer_test.cpp" "$root/source/backend/src/peer_transfer.cpp" \
  "$root/source/backend/src/title_id.cpp" "$root/source/backend/src/json_value.cpp" "$root/source/backend/src/signed_catalog.cpp" "$root/source/backend/src/digest.cpp" "$root/source/backend/src/content_scheme.cpp" \
  "$root/source/backend/src/json_writer.cpp" "$out/monocypher.o" "$out/monocypher-ed25519.o" -o "$out/native"
# A real exFAT image with sce_sys/param.json at its root, the layout ShadowMount+ installs.
mkdir -p "$out/image/sce_sys"
printf '{"titleId":"PPSA00013","contentVersion":"01.020.000","localizedParameters":{"defaultLanguage":"en-US","en-US":{"titleName":"Image Game"}}}' > "$out/image/sce_sys/param.json"
head -c 300000 /dev/urandom > "$out/image/eboot.bin"
printf '\x89PNG\r\n\x1a\nicon' > "$out/image/sce_sys/icon0.png"
COPYFILE_DISABLE=1 hdiutil create -quiet -size 8m -fs ExFAT -layout NONE -volname IMG -srcfolder "$out/image" -format UDRW "$out/img.dmg"
hdiutil convert -quiet "$out/img.dmg" -format UDTO -o "$out/img"
mkdir "$out/data"
"$out/native" "$out/data" "$out/img.cdr"
python3 -I "$root/tests/test_peer_companion.py"
