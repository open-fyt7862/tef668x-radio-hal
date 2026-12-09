// SPDX-License-Identifier: Apache-2.0
#include "tef668x/radio_core.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>

namespace tef668x {

namespace {

constexpr const char* kPower = "tef668x.power";
constexpr const char* kStatus = "tef668x.status";
constexpr const char* kRegion = "tef668x.region";

RegionPreset preset(const char* name, uint16_t fmMin, uint16_t fmMax, uint16_t fmStep, uint16_t amMin,
                    uint16_t amMax, uint16_t amStep, uint16_t deemphasis, bool rbds, bool rds) {
    RegionPreset p;
    p.name = name;
    p.config.fmMin = fmMin;
    p.config.fmMax = fmMax;
    p.config.fmStep = fmStep;
    p.config.amMin = amMin;
    p.config.amMax = amMax;
    p.config.amStep = amStep;
    p.config.deemphasisUs = deemphasis;
    p.config.rbds = rbds;
    p.rdsEnabled = rds;
    return p;
}

}  // namespace

const std::vector<RegionPreset>& regionPresets() {
    // FM in 10 kHz units, AM in kHz. The first entry is the default.
    static const std::vector<RegionPreset> presets = {
        preset("EUROPE", 8750, 10800, 10, 522, 1620, 9, 50, false, true),
        preset("AMERICAS", 8790, 10790, 20, 530, 1710, 10, 75, true, true),
        preset("JAPAN", 7600, 9500, 10, 522, 1629, 9, 50, false, false),
        preset("ITU1", 8750, 10800, 10, 522, 1620, 9, 50, false, true),
        preset("ITU2", 8750, 10800, 10, 530, 1710, 10, 75, true, true),
    };
    return presets;
}

const RegionPreset* findRegion(const std::string& name) {
    for (const auto& p : regionPresets())
        if (p.name == name) return &p;
    return nullptr;
}

bool ProgramState::operator==(const ProgramState& o) const {
    return freqKhz == o.freqKhz && am == o.am && pi == o.pi && ps == o.ps && radioText == o.radioText &&
           title == o.title && artist == o.artist && album == o.album && pty == o.pty && rbds == o.rbds &&
           tp == o.tp && ta == o.ta && signalQuality == o.signalQuality && tunable == o.tunable &&
           rdsClock == o.rdsClock;
}

std::string formatRdsClock(const RdsClock& c) {
    int off = std::abs(c.offsetHalfHours) * 30;
    char buf[40];
    std::snprintf(buf, sizeof buf, "%04d-%02d-%02dT%02d:%02dZ%c%02d:%02d", c.year, c.month, c.day, c.hour,
                  c.minute, c.offsetHalfHours < 0 ? '-' : '+', off / 60, off % 60);
    return buf;
}

int signalQualityFromLevel(int16_t levelTenthDbuv) {
    if (levelTenthDbuv <= 0) return 0;
    if (levelTenthDbuv >= 600) return 100;
    return levelTenthDbuv / 6;
}

RadioCore::RadioCore(Tuner& tuner, RadioListener& listener, NowMs now, RadioCoreConfig config)
    : tuner_(tuner), listener_(listener), now_(std::move(now)), config_(config),
      region_(&regionPresets().front()) {
    tuner_.setRegion(region_->config);
}

std::vector<BandRangeKhz> RadioCore::bandRanges() const {
    const RegionConfig& r = region_->config;
    return {
        {r.amMin, r.amMax, r.amStep, r.amStep},
        {r.fmMin * 10u, r.fmMax * 10u, r.fmStep * 10u, r.fmStep * 10u},
    };
}

int RadioCore::deemphasisFlags() const { return region_->config.deemphasisUs == 75 ? 2 : 1; }

int RadioCore::rdsFlags() const {
    if (!region_->rdsEnabled) return 0;
    return region_->config.rbds ? 2 : 1;
}

Band RadioCore::bandFor(uint32_t freqKhz) const {
    const RegionConfig& r = region_->config;
    return (freqKhz >= r.amMin && freqKhz <= r.amMax) ? Band::kAm : Band::kFm;
}

HalResult RadioCore::checkTune(uint32_t freqKhz) const {
    const RegionConfig& r = region_->config;
    if (freqKhz >= r.amMin && freqKhz <= r.amMax) {
        return (freqKhz - r.amMin) % r.amStep == 0 ? HalResult::kOk : HalResult::kInvalidArguments;
    }
    if (freqKhz >= r.fmMin * 10u && freqKhz <= r.fmMax * 10u) {
        return (freqKhz - r.fmMin * 10u) % (r.fmStep * 10u) == 0 ? HalResult::kOk : HalResult::kInvalidArguments;
    }
    return HalResult::kNotSupported;
}

void RadioCore::setStatus(Status s) {
    if (s == status_) return;
    status_ = s;
    listener_.onParametersUpdated({{kStatus, statusName(s)}});
}

bool RadioCore::ensurePowered() {
    lastKeepAlive_ = now_();
    if (tuner_.isPowered()) return true;
    Status s = tuner_.powerUp();
    setStatus(s);
    if (s != Status::kOk) {
        // Leave the lines in a known state; the next request tries again.
        tuner_.powerDown();
        return false;
    }
    return true;
}

// One recovery attempt after an I2C error while powered.
bool RadioCore::retryAfterError(Status s) {
    if (s != Status::kI2cError) return false;
    Status r = tuner_.recover();
    setStatus(r);
    return r == Status::kOk;
}

void RadioCore::tune(uint32_t freqKhz) {
    if (checkTune(freqKhz) != HalResult::kOk) {
        listener_.onTuneFailed(HalResult::kInvalidArguments, freqKhz);
        return;
    }
    if (!ensurePowered()) {
        listener_.onTuneFailed(HalResult::kInternalError, freqKhz);
        return;
    }
    Band b = bandFor(freqKhz);
    Status s = tuner_.tune(b, toUnits(b, freqKhz));
    if (s != Status::kOk && retryAfterError(s)) s = tuner_.tune(b, toUnits(b, freqKhz));
    if (s != Status::kOk) {
        setStatus(s);
        listener_.onTuneFailed(HalResult::kInternalError, freqKhz);
        return;
    }
    setStatus(Status::kOk);
    tuned();
}

void RadioCore::step(bool up) {
    if (!ensurePowered()) {
        listener_.onTuneFailed(HalResult::kInternalError, 0);
        return;
    }
    Status s = tuner_.step(up);
    if (s != Status::kOk && retryAfterError(s)) s = tuner_.step(up);
    if (s != Status::kOk) {
        setStatus(s);
        listener_.onTuneFailed(HalResult::kInternalError, 0);
        return;
    }
    tuned();
}

void RadioCore::seek(bool up) {
    if (!ensurePowered()) {
        listener_.onTuneFailed(HalResult::kInternalError, 0);
        return;
    }
    if (tuner_.frequency() == 0) {
        // Never tuned: start the search from the bottom of FM.
        Status s = tuner_.tune(Band::kFm, region_->config.fmMin);
        if (s != Status::kOk) {
            setStatus(s);
            listener_.onTuneFailed(HalResult::kInternalError, 0);
            return;
        }
    }
    const uint16_t start = tuner_.frequency();
    uint16_t found = start;
    Status s = tuner_.seek(up, config_.seek, &found);
    if (s != Status::kOk && retryAfterError(s)) s = tuner_.seek(up, config_.seek, &found);
    if (s != Status::kOk) {
        setStatus(s);
        listener_.onTuneFailed(HalResult::kInternalError, 0);
        return;
    }
    tuned();
    // The whole band was searched and the start frequency restored.
    if (found == start) listener_.onTuneFailed(HalResult::kTimeout, 0);
}

void RadioCore::tuned() {
    rds_.reset();
    program_ = {};
    program_.am = tuner_.band() == Band::kAm;
    program_.freqKhz = toKhz(tuner_.band(), tuner_.frequency());
    program_.rbds = region_->config.rbds;
    hasProgram_ = true;
    refreshQuality();
    reported_ = program_;
    listener_.onProgramChanged(program_);
}

void RadioCore::refreshQuality() {
    Quality q;
    if (tuner_.quality(q) != Status::kOk) return;
    program_.signalQuality = signalQualityFromLevel(q.levelTenthDbuv);
    const SeekThresholds& th = config_.seek;
    program_.tunable = q.levelTenthDbuv >= th.minLevelTenthDbuv && q.usnTenthPct <= th.maxUsnTenthPct &&
                       q.wamTenthPct <= th.maxWamTenthPct && std::abs(q.offsetTenthKhz) <= th.maxOffsetTenthKhz;
}

void RadioCore::report() {
    if (program_ == reported_) return;
    reported_ = program_;
    listener_.onProgramChanged(program_);
}

void RadioCore::poll() {
    if (!tuner_.isPowered()) return;
    if (now_() - lastKeepAlive_ >= config_.idlePowerDownMs) {
        powerDown();
        return;
    }
    if (!hasProgram_) return;

    if (!program_.am && region_->rdsEnabled) {
        for (int i = 0; i < config_.rdsGroupsPerPoll; ++i) {
            RdsBlocks g;
            bool ready = false;
            if (tuner_.readRds(g, ready) != Status::kOk || !ready) break;
            rds_.feed(g.block, g.error);
        }
        const RdsState& r = rds_.state();
        program_.pi = r.pi;
        program_.ps = r.ps;
        program_.radioText = r.radioText;
        program_.title = r.rtPlusTitle;
        program_.artist = r.rtPlusArtist;
        program_.album = r.rtPlusAlbum;
        program_.pty = r.pty;
        program_.tp = r.tp;
        program_.ta = r.ta;
        program_.rdsClock = r.clock ? formatRdsClock(*r.clock) : std::string();
    }

    const int before = program_.signalQuality;
    const bool tunableBefore = program_.tunable;
    refreshQuality();
    if (std::abs(program_.signalQuality - before) < config_.qualityChangeReport && program_.tunable == tunableBefore)
        program_.signalQuality = before;  // ignore small changes
    report();
}

void RadioCore::powerDown() {
    if (tuner_.isPowered()) tuner_.powerDown();
    hasProgram_ = false;
    listener_.onParametersUpdated({{kPower, "0"}});
}

void RadioCore::release() { powerDown(); }

std::vector<KeyValue> RadioCore::setParameters(const std::vector<KeyValue>& params) {
    std::vector<KeyValue> accepted;
    for (const auto& kv : params) {
        if (kv.key == kPower) {
            if (kv.value == "1") {
                // Keep-alive only: the chip powers up on the next tune.
                lastKeepAlive_ = now_();
                accepted.push_back(kv);
            } else if (kv.value == "0") {
                if (tuner_.isPowered()) tuner_.powerDown();
                hasProgram_ = false;
                accepted.push_back(kv);
            }
        } else if (kv.key == kRegion) {
            const RegionPreset* p = findRegion(kv.value);
            if (!p) continue;
            accepted.push_back(kv);
            if (p == region_) continue;
            region_ = p;
            tuner_.setRegion(p->config);
            if (tuner_.isPowered()) {
                // De-emphasis and RDS mode are set at power-up: boot again and
                // return to the same frequency if the new region has it.
                const uint32_t khz = program_.freqKhz;
                tuner_.powerDown();
                hasProgram_ = false;
                tune(checkTune(khz) == HalResult::kOk ? khz : p->config.fmMin * 10u);
            }
        }
        // tef668x.status is read-only; unknown keys are ignored.
    }
    return accepted;
}

std::vector<KeyValue> RadioCore::getParameters(const std::vector<std::string>& keys) const {
    std::vector<KeyValue> out;
    for (const auto& k : keys) {
        if (k == kPower)
            out.push_back({k, tuner_.isPowered() ? "1" : "0"});
        else if (k == kStatus)
            out.push_back({k, statusName(status_)});
        else if (k == kRegion)
            out.push_back({k, region_->name});
    }
    return out;
}

}  // namespace tef668x
