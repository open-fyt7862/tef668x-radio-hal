// SPDX-License-Identifier: Apache-2.0
// Argument parsing for tefctl, kept apart from main() so it can be unit tested.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "tef668x/tuner.h"

namespace tef668x::cli {

struct Options {
    std::string device = "/dev/i2c-4";
    // Directory with power/antenna/reset files, or "none" when another driver
    // already holds the lines (the stock 4.14 unit).
    std::string control = "/sys/devices/platform/fyt-ioctrl/radio";
    std::string patchDir;          // empty: no patch available (attach/id only)
    std::string patchModule;       // stock module file to read the patch from (excludes patchDir)
    std::string region = "eu";     // eu (50 us) or us (75 us, RBDS, 200 kHz FM step)
    uint32_t clockHz = 4000000;
    PowerTimings timings;
};

enum class Op { kId, kStatus, kUp, kAttach, kTune, kSeek, kStep, kQuality, kRds, kWait, kMute, kVolume, kDown, kRecover };

struct Command {
    Op op;
    Band band = Band::kFm;
    uint16_t freq = 0;     // kTune
    bool flag = false;     // kSeek/kStep: up; kMute: on
    int value = 0;         // kRds/kWait: seconds; kVolume: 0.1 dB
};

struct Parsed {
    Options options;
    std::vector<Command> commands;
    bool help = false;
};

// Parses "98.1" or "fm:98.1" (MHz, to 10 kHz units) and "1000" or "am:1000" (kHz).
bool parseFrequency(const std::string& s, Band& band, uint16_t& freq, std::string& error);

// Parses argv (without the program name). Returns false with `error` set.
bool parse(const std::vector<std::string>& args, Parsed& out, std::string& error);

RegionConfig regionFor(const std::string& name);

const char* usage();

}  // namespace tef668x::cli
