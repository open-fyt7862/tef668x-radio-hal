// SPDX-License-Identifier: Apache-2.0
// High-level TEF668x tuner: power-up, start-up patch, tune, seek, quality, RDS.
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "tef668x/commands.h"
#include "tef668x/patch.h"
#include "tef668x/radio_control.h"

namespace tef668x {

enum class Band { kFm, kAm };

enum class Status {
    kOk,
    kNoPatch,
    kNoControl,
    kI2cError,
    kNoChip,
    kInvalidArgument,
    kNotPowered,
};

const char* statusName(Status s);  // "ok", "no_patch", ... (HAL vendor parameter values)

// Line timings in milliseconds. Defaults come from the stock driver's observed
// behaviour; they are parameters so the bench gate can correct them.
struct PowerTimings {
    int offSettle = 700;      // reset asserted, power off
    int powerSettle = 100;    // after power and antenna on
    int resetHold = 700;      // reset held with power on
    int resetRelease = 100;   // after reset released
    int recoverOff = 50;      // recovery: power off time
    int recoverOn = 5;        // recovery: after power back on
    int firmwareStart = 50;   // after the start command
    int activate = 100;       // after Activate
};

struct RegionConfig {
    // FM in 10 kHz units, AM in kHz.
    uint16_t fmMin = 8750, fmMax = 10800, fmStep = 10;
    uint16_t amMin = 522, amMax = 1620, amStep = 9;
    uint16_t deemphasisUs = 50;   // 50 or 75
    bool rbds = false;            // North American variant of RDS
};

struct Quality {
    bool valid = false;
    uint16_t status = 0;
    int16_t levelTenthDbuv = 0;   // 0.1 dBuV
    uint16_t usnTenthPct = 0;     // ultrasonic noise, 0.1 %
    uint16_t wamTenthPct = 0;     // wideband multipath, 0.1 %
    int16_t offsetTenthKhz = 0;   // 0.1 kHz
    uint16_t bandwidthTenthKhz = 0;
    uint16_t modulationTenthPct = 0;
};

struct SeekThresholds {
    int16_t minLevelTenthDbuv = 200;
    uint16_t maxUsnTenthPct = 200;
    uint16_t maxWamTenthPct = 200;
    int16_t maxOffsetTenthKhz = 100;
    int settleMs = 40;
};

struct Identification {
    uint16_t device = 0, hwVersion = 0, swVersion = 0;
};

// One raw RDS group as the chip reports it. Error levels per block:
// 0 none, 1 small corrected, 2 large corrected, 3 uncorrectable.
struct RdsBlocks {
    uint16_t block[4] = {0, 0, 0, 0};
    uint8_t error[4] = {3, 3, 3, 3};
};

// A register write applied after boot, e.g. from a board settings table.
struct Setting {
    Module module;
    uint8_t command;
    std::vector<uint16_t> params;
};

// Reference clock sent at boot. Our board uses 4 MHz, type 0.
struct ReferenceClock {
    uint32_t hz = 4000000;
    uint16_t type = 0;
};

class Tuner {
public:
    Tuner(Transport& t, RadioControl& control, PatchProvider& patches, Clock& clock = realClock());

    void setTimings(const PowerTimings& t) { timings_ = t; }
    void setReferenceClock(const ReferenceClock& c) { refClock_ = c; }
    void setRegion(const RegionConfig& r) { region_ = r; }
    const RegionConfig& region() const { return region_; }
    // Extra settings applied after Activate and before the region settings.
    void setBootSettings(std::vector<Setting> s) { bootSettings_ = std::move(s); }

    // Full cold power-up: lines, patch upload, clock, activate, settings.
    Status powerUp();
    // Recovery when the chip stops answering: power cycle without reset, boot
    // again, restore the last frequency.
    Status recover();
    // Mute, antenna off, power off, reset asserted.
    Status powerDown();
    // Adopts a chip that is already booted and active (for example by an
    // earlier bench command), without touching the lines or uploading the
    // patch. Fails with kNotPowered if the operation status is below 2
    // (assumed: 0 boot, 1 idle, 2 or more active).
    Status attach(Band band = Band::kFm);
    bool isPowered() const { return powered_; }

    Status tune(Band band, uint16_t freq, TuneMode mode = TuneMode::kPreset);
    // Steps from the current frequency in `up` direction until a station passes
    // `th`, wrapping once around the band. Returns kOk with the found frequency
    // tuned, or kOk with the start frequency restored if none is found.
    Status seek(bool up, const SeekThresholds& th = {}, uint16_t* found = nullptr);
    Status step(bool up);

    Status quality(Quality& out);
    // Reads one group if the chip has one ready. `ready` is false otherwise.
    Status readRds(RdsBlocks& out, bool& ready);
    Status setMute(bool muted);
    Status setVolume(int16_t tenthDb);
    Status identify(Identification& out);
    Status operationStatus(uint16_t& out);

    Band band() const { return band_; }
    uint16_t frequency() const { return freq_; }
    int patchVersion() const { return patchVersion_; }
    const std::string& lastError() const { return error_; }

private:
    Status lines();
    Status bootChip();
    Status uploadBlock(uint16_t control, const std::vector<uint8_t>& data);
    Status applyRegion();
    Status fail(Status s, const std::string& msg);
    Module bandModule() const { return band_ == Band::kFm ? Module::kFm : Module::kAm; }
    bool inBand(Band b, uint16_t f) const;

    Commander cmd_;
    RadioControl& control_;
    PatchProvider& patches_;
    Clock& clock_;
    PowerTimings timings_;
    RegionConfig region_;
    ReferenceClock refClock_;
    std::vector<Setting> bootSettings_;
    bool powered_ = false;
    Band band_ = Band::kFm;
    uint16_t freq_ = 0;
    int patchVersion_ = 0;
    std::string error_;
};

}  // namespace tef668x
