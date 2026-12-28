// C++20, title_id.hpp — reads a PS5 title ID from param.json, param.sfo or an exFAT image.
#pragma once

#include <cstddef>
#include <string>

namespace prospero {

// The form ShadowMount+ accepts: 4 uppercase letters and 5 digits, not a system NPXS title.
bool ValidTitleId(const std::string &id);
// version: the title's own version string, as ShadowMount+ shows it (e.g. 01.010.000).
struct TitleInfo { std::string id, name, version; };
// titleId, the default language's titleName and contentVersion (else masterVersion) from a param.json
// body; empty fields when absent.
TitleInfo TitleFromParamJson(const std::string &body);
// TITLE_ID, TITLE and APP_VER (else VERSION) from a param.sfo body; empty fields when absent or malformed.
TitleInfo TitleFromParamSfo(const std::string &body);
// Reads one file (e.g. "sce_sys/param.json") from an exFAT image open on fd, without mounting it.
bool ReadExfatFile(int fd, const std::string &inner_path, size_t max_bytes, std::string *out);
// Title of an exFAT image open on fd, read like ShadowMount+: sce_sys/param.json first, else
// sce_sys/param.sfo. Empty fields when the image holds neither or the file has no title ID.
TitleInfo ExfatTitle(int fd);
// Title of a PS4/PS5 package open on fd, from the content ID in its header (UP9000-PPSA00003_00-...).
TitleInfo PkgTitle(int fd);
// Extensions ShadowMount+ mounts as game images: .exfat, .ffpkg (UFS), .ffpfs and .ffpfsc (PFS).
bool GameImageName(const std::string &name);
bool PkgName(const std::string &name);

} // namespace prospero
