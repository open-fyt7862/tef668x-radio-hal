// SPDX-License-Identifier: Apache-2.0
// Patch provider for files the user supplies. This repository ships no patch:
// the files come from the user's own device or backup.
#pragma once

#include <cstddef>
#include <string>

#include "tef668x/patch.h"

namespace tef668x {

// Reads `<dir>/<version>.patch` and, if present, `<dir>/<version>.lut`, for
// example `102.patch` and `102.lut`. Both are raw bytes in upload order.
class DirectoryPatchProvider : public PatchProvider {
public:
    // Files larger than this are refused (a TEF668x patch is a few KiB).
    static constexpr size_t kMaxFileBytes = 64 * 1024;

    explicit DirectoryPatchProvider(std::string dir) : dir_(std::move(dir)) {}
    bool load(int version, PatchSet& out, std::string& error) override;

private:
    std::string dir_;
};

// Reads a whole file of at most `maxBytes`. `missing` is set when the file does
// not exist (as opposed to failing to read it).
bool readSmallFile(const std::string& path, size_t maxBytes, std::vector<uint8_t>& out, bool& missing,
                   std::string& error);

}  // namespace tef668x
