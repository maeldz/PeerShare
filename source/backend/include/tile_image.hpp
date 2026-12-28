// C++20, tile_image.hpp — PeerShare's home-screen tile: an exFAT deeplink app that ShadowMount+ installs.
#pragma once
#include "config.hpp"

namespace prospero {

extern const unsigned char kTileImage[];     // zlib-compressed PeerShare.exfat (bundled_tile_image.cpp)
extern const unsigned int kTileImageSize;
extern const unsigned int kTileImageRawSize;

// Writes the tile image to /data/homebrew/PeerShare.exfat when the tile (PSHR00001) is not installed
// and the image is not there yet. ShadowMount+ then mounts it and adds the icon to the home screen.
void InstallTileIfNeeded();

} // namespace prospero
