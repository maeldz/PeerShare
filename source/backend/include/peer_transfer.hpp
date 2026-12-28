// C++20, peer_transfer.hpp — LAN title sharing, catalog and resumable receiving, PS5/macOS.
#pragma once
#include <cstdint>
#include <string>
#include <vector>
namespace prospero {
struct PeerReply { int status = 200; std::string body; bool binary = false; };
// state_dir holds the cached catalog, the transfer state and downloads in progress. library_dir is the
// folder this console serves and installs into (ShadowMount+ scans /data/homebrew). apps_dir lists
// installed titles, one folder per title ID.
void PeerInit(const std::string &state_dir, const std::string &library_dir = "/data/homebrew",
              const std::string &apps_dir = "/user/app");
// ShadowMount+'s API, which identifies games in every format. Empty disables it (tests).
void PeerSetShadowMountUrl(const std::string &url);
// Internet rendezvous (GET <url>/api/tracker/peers) consulted by PeerDiscover; empty disables it.
void PeerSetTrackerUrl(const std::string &url);
std::string PeerTrackerUrl();
bool PeerBusy();
std::string PeerStatus();
// One-off share of a path behind a pairing code. Only titles in the catalog are included.
bool PeerShare(const std::string &path, std::string *error);
void PeerStopShare();
PeerReply PeerManifest(const std::string &code);
PeerReply PeerChunk(const std::string &code, size_t index, uint64_t offset);
bool PeerReceive(const std::string &host, int port, const std::string &code,
                 const std::string &folder, std::string *error);
bool PeerControl(const std::string &action, std::string *error);
// Every title in the library that the signed catalog lists, served to the LAN without a code.
// reviewer: address of a LAN client asking with ?all=1; it also sees titles not in the catalog
// (marked "approved":false) and may fetch their manifests, to propose them.
PeerReply PeerCatalog(const std::string &reviewer = "");
// The title's manifest (202 while its files are listed).
PeerReply PeerCatalogManifest(const std::string &title, const std::string &reviewer = "");
// LAN only: works out the content value of a title (ps5pkg: header and container; otherwise
// 4 MiB SHA-256 pieces), 202 while it runs, then {title,size,content,scheme}.
PeerReply PeerCatalogFingerprint(const std::string &title, const std::string &client);
// LAN only: the pieces document of the last fingerprint of a title, for catalog/pieces/<content>.json.
PeerReply PeerCatalogPieces(const std::string &title, const std::string &client);
// Fingerprints a file or folder outside the library (tests and the Linux tools).
bool PeerFingerprintPath(const std::string &path, const std::string &title, std::string *content,
                         std::string *scheme, std::string *doc, std::string *error);
// `client` (the downloader's address) counts it as a peer of that title for the catalog's swarm numbers.
PeerReply PeerCatalogChunk(const std::string &title, size_t index, uint64_t offset, const std::string &client = "");
// Finds PeerShare consoles on the local subnet (and in extra_hosts) and lists the titles they serve,
// leaving out titles this console already has and titles the catalog does not list.
std::string PeerDiscover(const std::vector<std::string> &extra_hosts);
// Downloads one catalog title and moves it into the library once every file is verified.
// Starts a catalog download, or queues it while another runs; the payload starts queued ones itself.
// extra_hosts: other consoles serving the same title, used as additional sources when their files match.
bool PeerDownload(const std::string &host, int port, const std::string &title, std::string *error,
                  const std::string &name = "", uint64_t size = 0, const std::vector<std::string> &extra_hosts = {});
bool PeerQueueRemove(const std::string &title);
// After PeerInit at startup: continues a download the previous run was in the middle of, else the queue.
void PeerResumeInterrupted();
void PeerClearHistory();
// Fetches a newer signed catalog from the project repository (discovery does too).
void PeerSyncCatalog();
// Base URL of the catalog folder: signed/<public key>.json and pieces/<content>.json are read under it;
// built in as CATALOG_URL. Empty: none fetched.
void PeerSetCatalogUrl(const std::string &url);
// icon0.png of a title this console serves, for the catalog art.
PeerReply PeerCatalogIcon(const std::string &title);
}
