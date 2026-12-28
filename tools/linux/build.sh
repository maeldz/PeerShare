#!/usr/bin/env bash
# Builds PeerShare for Linux (Debian/Ubuntu/Kali): the PS5 engine, routes and page, unchanged.
#   apt install g++ libmicrohttpd-dev libcurl4-openssl-dev libssl-dev
#   tools/linux/build.sh            -> build/peershare-linux
# PEERSHARE_CATALOG_KEY=<hex> and PEERSHARE_CATALOG_URL turn on the signed catalog, as CATALOG_KEY does on the console.
# Run it with a writable /data/PeerShare and /data/homebrew (titles), as on the console.
set -euo pipefail
root=$(cd "$(dirname "$0")/../.." && pwd)
src="$root/source/backend/src"
mkdir -p "$root/build"
mono="$root/source/third_party/monocypher"
gcc -std=c99 -O2 -c "$mono/monocypher.c" -o "$root/build/monocypher.o"
gcc -std=c99 -O2 -c "$mono/monocypher-ed25519.c" -o "$root/build/monocypher-ed25519.o"
g++ -std=c++20 -O2 -Wall -DPEER_OPENSSL -I"$root/source/backend/include" \
  "$root/tools/linux/linux_host.cpp" "$src/peer_routes.cpp" "$src/peer_transfer.cpp" "$src/title_id.cpp" \
  "$src/json_value.cpp" "$src/json_writer.cpp" "$src/ui_page.cpp" "$src/signed_catalog.cpp" "$src/digest.cpp" "$src/content_scheme.cpp" \
  "$root/build/monocypher.o" "$root/build/monocypher-ed25519.o" \
  -lmicrohttpd -lcurl -lcrypto -lpthread -o "$root/build/peershare-linux"
echo "$root/build/peershare-linux"
