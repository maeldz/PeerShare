// C++20, file_jobs_stubs.cpp — the upload and file-read hooks that http_server.cpp calls.
// PeerShare registers no upload routes and runs no file-job queue, so every hook reports idle
// and any upload reservation is refused.
#include "file_jobs.hpp"

namespace prospero {

bool FileMutationInProgress() { return false; }

bool BeginFileRead(const std::string &, std::string *) { return true; }

void EndFileRead(const std::string &) {}

bool ReserveFileUpload(const std::string &, const std::string &, bool, std::string *err) {
    if (err) *err = "uploads are not available in PeerShare";
    return false;
}

void IdleFileUpload(const std::string &, const std::string &) {}

void ReleaseFileUpload(const std::string &, const std::string &) {}

void CancelFileUpload(const std::string &, const std::string &) {}

} // namespace prospero
