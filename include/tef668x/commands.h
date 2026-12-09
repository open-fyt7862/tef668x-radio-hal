// SPDX-License-Identifier: Apache-2.0
// TEF668x command encoding.
//
// A command is [module, command, index, then 16-bit parameters, big-endian].
// A query writes [module, command, index] and then reads 16-bit words,
// big-endian. Module and command numbers follow the public TEF668x interface as
// used by open receiver firmware; anything marked "inference" is to be confirmed
// on the bench (gate G-RAD-2).
#pragma once

#include <cstdint>
#include <initializer_list>
#include <vector>

#include "tef668x/transport.h"

namespace tef668x {

enum class Module : uint8_t {
    kFm = 32,
    kAm = 33,
    kAudio = 48,
    kAppl = 64,
};

namespace cmd {
// FM and AM modules (same numbers in both).
inline constexpr uint8_t kTuneTo = 1;
inline constexpr uint8_t kSetDeemphasis = 31;     // FM only
inline constexpr uint8_t kSetRds = 81;            // FM only
inline constexpr uint8_t kGetQualityStatus = 128;
inline constexpr uint8_t kGetQualityData = 129;
inline constexpr uint8_t kGetRdsStatus = 130;     // FM only
inline constexpr uint8_t kGetRdsData = 131;       // FM only
// AUDIO module.
inline constexpr uint8_t kSetVolume = 10;
inline constexpr uint8_t kSetMute = 11;
inline constexpr uint8_t kSetInput = 12;
// APPL module.
inline constexpr uint8_t kSetOperationMode = 1;
inline constexpr uint8_t kSetReferenceClock = 4;
inline constexpr uint8_t kActivate = 5;
inline constexpr uint8_t kGetOperationStatus = 128;
inline constexpr uint8_t kGetIdentification = 130;
}  // namespace cmd

// Tune_To modes.
enum class TuneMode : uint16_t {
    kPreset = 1,  // tune and mute briefly
    kSearch = 2,  // tune for a quality check while seeking
    kJump = 4,
};

// Raw start-up interface (before the chip runs its firmware). Bytes are written
// as-is, not in the module/command format.
namespace boot {
inline constexpr uint8_t kControl = 0x1C;   // followed by a 16-bit control word
inline constexpr uint8_t kData = 0x1B;      // followed by up to kChunk data bytes
inline constexpr uint8_t kStart = 0x14;     // followed by 0x0001: run firmware
inline constexpr uint16_t kControlIdle = 0x0000;
inline constexpr uint16_t kControlPatch = 0x0074;
inline constexpr uint16_t kControlLut = 0x0075;
inline constexpr size_t kChunk = 24;
}  // namespace boot

// Encodes and sends commands over a Transport.
class Commander {
public:
    explicit Commander(Transport& t) : t_(t) {}

    // Sends [module, command, 1, params...].
    bool send(Module m, uint8_t command, std::initializer_list<uint16_t> params);
    bool send(Module m, uint8_t command, const std::vector<uint16_t>& params);
    // Writes [module, command, 1] then reads `count` words into `out`.
    bool query(Module m, uint8_t command, size_t count, std::vector<uint16_t>& out);
    // Raw bytes, for the start-up interface.
    bool raw(const std::vector<uint8_t>& bytes);

    Transport& transport() { return t_; }

    static std::vector<uint8_t> encode(Module m, uint8_t command, const std::vector<uint16_t>& params);

private:
    Transport& t_;
};

}  // namespace tef668x
