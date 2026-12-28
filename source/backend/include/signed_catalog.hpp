// C++20, signed_catalog.hpp — the signed catalog: which title contents consoles accept.
//
// catalog/titles.json in the project's GitHub repository is signed by its GitHub Actions workflow
// (Ed25519, key in a repository secret) and published as catalog/signed/<key>.json. The payload is
// built with the workflow's public key. The console's HTTPS does not check certificates, so a list
// is only accepted when its signature checks against that key, whoever delivered it. The newest list
// (highest seq) replaces the older one, so removing a title revokes it and an old list cannot be
// replayed.
//
// Envelope: {"payload":"<JSON text, ASCII>","key":"<public key, 64 hex>","sig":"<128 hex>"}
// Payload:  {"format":1,"seq":N,
//            "titles":[{"title":"PPSA00003","version":"01.000.000","size":N,"content":"<64 hex>","name":"..."}]}
// The signature covers the payload bytes exactly as they appear in the string.
#pragma once
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace prospero {
struct Approval {
    std::string title, version, name, content;
    uint64_t size = 0;
};
// Public keys (64 hex each) whose lists are accepted. With none, no list is accepted and
// nothing is shared. Invalid keys are ignored.
void SignedCatalogSetKeys(const std::vector<std::string> &keys);
// "a,b,c" -> keys, for the value baked into the build or passed in the environment.
std::vector<std::string> SignedCatalogParseKeys(const std::string &list);
bool SignedCatalogEnabled();
size_t SignedCatalogKeyCount();
std::vector<std::string> SignedCatalogKeys();
// Loads the lists saved in dir (one <key>.json each) and saves accepted ones there. Empty: memory only.
void SignedCatalogInit(const std::string &dir);
// Verifies an envelope and keeps it when it is newer than the list held for its key. An identical
// copy of the held list is accepted without change; an older or same-seq different one is refused.
bool SignedCatalogAccept(const std::string &envelope, std::string *error);
// Every list held: {"catalogs":[envelope,...]}
std::string SignedCatalogJson();
// Public key -> seq of the list held for it.
std::map<std::string, uint64_t> SignedCatalogSeqs();
// Entries of every list held.
std::vector<Approval> SignedCatalogApprovals();
// Clears every list held in memory (tests).
void SignedCatalogReset();
}
