// SPDX-License-Identifier: Apache-2.0
#include "tef668x/file_patch.h"

#include <cerrno>
#include <cstring>
#include <fstream>
#include <sys/stat.h>

namespace tef668x {

bool readSmallFile(const std::string& path, size_t maxBytes, std::vector<uint8_t>& out, bool& missing,
                   std::string& error) {
    missing = false;
    out.clear();
    struct stat st {};
    if (::stat(path.c_str(), &st) != 0) {
        missing = errno == ENOENT;
        error = "stat " + path + ": " + std::strerror(errno);
        return false;
    }
    if (!S_ISREG(st.st_mode)) {
        error = path + ": not a regular file";
        return false;
    }
    if (static_cast<unsigned long long>(st.st_size) > maxBytes) {
        error = path + ": larger than " + std::to_string(maxBytes) + " bytes";
        return false;
    }
    std::ifstream f(path, std::ios::binary);
    if (!f) {
        error = "open " + path + ": " + std::strerror(errno);
        return false;
    }
    out.resize(static_cast<size_t>(st.st_size));
    f.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(out.size()));
    if (f.gcount() != static_cast<std::streamsize>(out.size()) || f.bad()) {
        error = "read " + path + " failed";
        return false;
    }
    return true;
}

bool DirectoryPatchProvider::load(int version, PatchSet& out, std::string& error) {
    const std::string base = dir_ + "/" + std::to_string(version);
    bool missing = false;
    PatchSet set;
    set.version = version;
    if (!readSmallFile(base + ".patch", kMaxFileBytes, set.patch, missing, error)) {
        if (missing) error = "no patch for version " + std::to_string(version) + " (" + base + ".patch)";
        return false;
    }
    if (set.patch.empty()) {
        error = base + ".patch is empty";
        return false;
    }
    std::string lutError;
    if (!readSmallFile(base + ".lut", kMaxFileBytes, set.lut, missing, lutError)) {
        if (!missing) {
            error = lutError;
            return false;
        }
        set.lut.clear();  // no LUT for this version
    }
    out = std::move(set);
    return true;
}

}  // namespace tef668x
