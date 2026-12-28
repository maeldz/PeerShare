// C++20, moderation.hpp — signed catalogs: which title contents trusted moderators approved.
//
// A moderator publishes a list of approvals signed with an Ed25519 key that never leaves their
// machine. The payload consoles trust is built with the moderators' public keys. The signed lists
// are published in the project's GitHub repository (catalog/signed/<key>.json); the console's HTTPS
// does not check certificates, so a list is only accepted when its signature checks against one of
// those keys, whoever delivered it. Each moderator's newest list (highest seq) replaces the older
// one, so removing a title from it revokes the approval and an old list cannot be replayed.
//
// Envelope: {"payload":"<JSON text, ASCII>","key":"<public key, 64 hex>","sig":"<128 hex>"}
// Payload:  {"format":1,"moderator":"name","seq":N,
//            "titles":[{"title":"PPSA00003","version":"01.000.000","size":N,"content":"<64 hex>","name":"..."}]}
// The signature covers the payload bytes exactly as they appear in the string.
#pragma once
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace prospero {
struct Approval {
    std::string title, version, name, content, moderator;
    uint64_t size = 0;
};
// Public keys (64 hex each) whose lists are accepted. With none, moderation is off and the
// allowlist alone decides, as before. Invalid keys are ignored.
void ModerationSetKeys(const std::vector<std::string> &keys);
// "a,b,c" -> keys, for the value baked into the build or passed in the environment.
std::vector<std::string> ModerationParseKeys(const std::string &list);
bool ModerationEnabled();
size_t ModerationKeyCount();
std::vector<std::string> ModerationKeys();
// Loads the lists saved in dir (one <key>.json each) and saves accepted ones there. Empty: memory only.
void ModerationInit(const std::string &dir);
// Verifies an envelope and keeps it when it is newer than the list held for its key. An identical
// copy of the held list is accepted without change; an older or same-seq different one is refused.
bool ModerationAccept(const std::string &envelope, std::string *error);
// Every list held: {"catalogs":[envelope,...]}
std::string ModerationJson();
// Public key -> seq of the list held for it.
std::map<std::string, uint64_t> ModerationSeqs();
// Approvals of every list held, from every trusted moderator.
std::vector<Approval> ModerationApprovals();
// Clears every list held in memory (tests).
void ModerationReset();
}
