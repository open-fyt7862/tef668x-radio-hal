// SPDX-License-Identifier: Apache-2.0
// RDS/RBDS group decoder (IEC 62106 groups 0A/0B, 2A/2B, 3A, 4A and RT+).
// Independent of the tuner: feed it blocks A-D with per-block error levels.
#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <set>
#include <string>

namespace tef668x {

struct RdsClock {
    int year = 0, month = 0, day = 0;     // UTC date
    int hour = 0, minute = 0;             // UTC time
    int offsetHalfHours = 0;              // local offset, signed
};

struct RtPlusTag {
    uint8_t contentType = 0;   // 1 = item title, 4 = item artist, 2 = album ...
    uint8_t start = 0;
    uint8_t length = 0;        // number of characters (already +1)
};

struct RdsState {
    std::optional<uint16_t> pi;
    uint8_t pty = 0;
    bool tp = false;
    bool ta = false;
    bool music = true;
    std::string ps;                 // complete 8-char name, empty until complete
    std::string radioText;          // complete text, empty until complete
    std::set<uint32_t> afKhz;       // alternative FM frequencies, kHz
    std::optional<RdsClock> clock;
    bool rtPlusRunning = false;
    std::string rtPlusTitle;
    std::string rtPlusArtist;
    std::string rtPlusAlbum;
};

class RdsDecoder {
public:
    // Highest per-block error level accepted (0 none ... 3 uncorrectable).
    explicit RdsDecoder(uint8_t maxError = 1) : maxError_(maxError) {}

    // Returns true if any field of the state changed.
    bool feed(const uint16_t block[4], const uint8_t error[4]);
    const RdsState& state() const { return state_; }
    // Clears everything, e.g. after a tune.
    void reset();

    // RDS character set (IEC 62106 annex E) to UTF-8: one RDS byte, or a run of them.
    static std::string charToUtf8(uint8_t c);
    static std::string bytesToUtf8(const uint8_t* p, size_t n);

private:
    bool ok(const uint8_t e[4], int i) const { return e[i] <= maxError_; }
    bool groupPs(uint16_t b, uint16_t d, const uint8_t e[4]);
    bool groupAf(uint16_t c);
    bool groupRt(bool versionB, uint16_t b, uint16_t c, uint16_t d, const uint8_t e[4]);
    bool groupOda(uint16_t b, uint16_t d);
    bool groupCt(uint16_t b, uint16_t c, uint16_t d);
    bool groupRtPlus(uint16_t b, uint16_t c, uint16_t d);
    void publishRtPlus();

    uint8_t maxError_;
    RdsState state_;
    std::array<uint8_t, 8> psBuf_{};
    uint8_t psMask_ = 0;
    std::array<uint8_t, 64> rtBuf_{};
    uint16_t rtMask_ = 0;          // one bit per 4-char (A) or 2-char (B) segment
    int rtAbFlag_ = -1;
    bool rtVersionB_ = false;
    int rtPlusGroupType_ = -1;     // group type code carrying RT+ (type<<1 | B)
    std::array<RtPlusTag, 2> rtPlusTags_{};
    // Bytes of the published radiotext (state_.radioText), for the RT+ cuts.
    std::array<uint8_t, 64> rtText_{};
    int rtLen_ = 0;
};

}  // namespace tef668x
