// SPDX-License-Identifier: Apache-2.0
// Start-up patch input. This repository ships no patch bytes: a provider reads
// them at runtime from a source on the device (for example the stock module
// file on a read-only partition) or from a file the user supplies.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace tef668x {

struct PatchSet {
    int version = 0;               // e.g. 102 or 205
    std::vector<uint8_t> patch;    // firmware patch image
    std::vector<uint8_t> lut;      // lookup table that follows it
};

class PatchProvider {
public:
    virtual ~PatchProvider() = default;
    // Fills `out` with the set for `version`. Returns false with `error` set if
    // the source is missing, unreadable or has no set for that version.
    virtual bool load(int version, PatchSet& out, std::string& error) = 0;
};

// Chip version used to pick a patch set, from Get_Identification words:
// 100 * major(hw) + major(sw). A chip reporting hw 0x0100, sw 0x0200 gives 102.
inline int chipPatchVersion(uint16_t hwVersion, uint16_t swVersion) {
    return 100 * (hwVersion >> 8) + (swVersion >> 8);
}

// Version assumed when the chip cannot be identified before boot.
inline constexpr int kDefaultPatchVersion = 102;

}  // namespace tef668x
