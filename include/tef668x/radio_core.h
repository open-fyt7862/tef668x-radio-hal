// SPDX-License-Identifier: Apache-2.0
// The broadcastradio HAL's behaviour, without any Android types.
//
// The AIDL service in android/hal/ is a thin adapter around this class, so the
// behaviour is covered by host tests. RadioCore is single-threaded: the
// adapter calls it from one worker thread only.
#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "tef668x/rds.h"
#include "tef668x/tuner.h"

namespace tef668x {

// Same numeric values as android.hardware.broadcastradio.Result.
enum class HalResult : int32_t {
    kOk = 0,
    kInternalError = 1,
    kInvalidArguments = 2,
    kInvalidState = 3,
    kNotSupported = 4,
    kTimeout = 5,
    kCanceled = 6,
    kUnknownError = 7,
};

struct KeyValue {
    std::string key;
    std::string value;
    bool operator==(const KeyValue& o) const { return key == o.key && value == o.value; }
};

// One AM or FM band range in kHz, as AmFmBandRange reports it.
struct BandRangeKhz {
    uint32_t lowerKhz = 0, upperKhz = 0, spacingKhz = 0, seekSpacingKhz = 0;
};

// Named region presets (vendor parameter tef668x.region).
struct RegionPreset {
    std::string name;
    RegionConfig config;
    bool rdsEnabled = true;  // false: neither RDS nor RBDS is reported
};
const std::vector<RegionPreset>& regionPresets();
const RegionPreset* findRegion(const std::string& name);

// What the HAL reports for the current station (maps to ProgramInfo).
struct ProgramState {
    uint32_t freqKhz = 0;
    bool am = false;
    std::optional<uint16_t> pi;
    std::string ps, radioText, title, artist, album;
    uint8_t pty = 0;
    bool rbds = false;          // pty is an RBDS code, not an RDS code
    bool tp = false, ta = false;
    int signalQuality = 0;      // 0-100
    bool tunable = false;       // signal passes the seek thresholds
    std::string rdsClock;       // vendorInfo tef668x.rds.ct, empty if none
    bool operator==(const ProgramState& o) const;
    bool operator!=(const ProgramState& o) const { return !(*this == o); }
};

class RadioListener {
public:
    virtual ~RadioListener() = default;
    // freqKhz is 0 when the failure is not about one frequency (seek).
    virtual void onTuneFailed(HalResult result, uint32_t freqKhz) = 0;
    virtual void onProgramChanged(const ProgramState& state) = 0;
    virtual void onParametersUpdated(const std::vector<KeyValue>& params) = 0;
};

struct RadioCoreConfig {
    int64_t idlePowerDownMs = 180000;  // no keep-alive for this long: power down
    int rdsGroupsPerPoll = 8;
    int qualityChangeReport = 5;       // report signalQuality changes of at least this
    SeekThresholds seek;
};

class RadioCore {
public:
    using NowMs = std::function<int64_t()>;

    RadioCore(Tuner& tuner, RadioListener& listener, NowMs now, RadioCoreConfig config = {});

    // Static data for getProperties / getAmFmRegionConfig.
    std::vector<BandRangeKhz> bandRanges() const;
    int deemphasisFlags() const;  // AmFmRegionConfig DEEMPHASIS_D50 = 1, D75 = 2
    int rdsFlags() const;         // AmFmRegionConfig RDS = 1, RBDS = 2

    // Synchronous checks the adapter runs before queueing work.
    HalResult checkTune(uint32_t freqKhz) const;

    // Work, run on the worker thread. Results go to the listener.
    void tune(uint32_t freqKhz);
    void seek(bool up);
    void step(bool up);
    // Reads RDS and quality, reports changes, powers down when idle.
    void poll();
    // Client went away (unsetTunerCallback): power down.
    void release();

    std::vector<KeyValue> setParameters(const std::vector<KeyValue>& params);
    std::vector<KeyValue> getParameters(const std::vector<std::string>& keys) const;

    const ProgramState& program() const { return program_; }
    Status status() const { return status_; }
    const std::string& regionName() const { return region_->name; }

private:
    bool ensurePowered();
    bool retryAfterError(Status s);
    void setStatus(Status s);
    void tuned();
    void refreshQuality();
    void report();
    Band bandFor(uint32_t freqKhz) const;
    uint16_t toUnits(Band b, uint32_t khz) const { return static_cast<uint16_t>(b == Band::kFm ? khz / 10 : khz); }
    uint32_t toKhz(Band b, uint16_t units) const { return b == Band::kFm ? units * 10u : units; }
    void powerDown();

    Tuner& tuner_;
    RadioListener& listener_;
    NowMs now_;
    RadioCoreConfig config_;
    const RegionPreset* region_;
    RdsDecoder rds_;
    ProgramState program_;
    ProgramState reported_;
    bool hasProgram_ = false;
    Status status_ = Status::kOk;
    int64_t lastKeepAlive_ = 0;
};

// RDS clock as "YYYY-MM-DDTHH:MMZ+HH:MM" (UTC time, then the local offset).
std::string formatRdsClock(const RdsClock& c);
// Level in 0.1 dBuV to 0-100 (0 dBuV -> 0, 60 dBuV and more -> 100).
int signalQualityFromLevel(int16_t levelTenthDbuv);

}  // namespace tef668x
