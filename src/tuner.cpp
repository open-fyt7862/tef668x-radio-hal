// SPDX-License-Identifier: Apache-2.0
#include "tef668x/tuner.h"

#include <algorithm>
#include <cstdlib>

namespace tef668x {

const char* statusName(Status s) {
    switch (s) {
        case Status::kOk: return "ok";
        case Status::kNoPatch: return "no_patch";
        case Status::kNoControl: return "no_control";
        case Status::kI2cError: return "i2c_error";
        case Status::kNoChip: return "no_chip";
        case Status::kInvalidArgument: return "invalid_argument";
        case Status::kNotPowered: return "not_powered";
    }
    return "unknown";
}

Tuner::Tuner(Transport& t, RadioControl& control, PatchProvider& patches, Clock& clock)
    : cmd_(t), control_(control), patches_(patches), clock_(clock) {}

Status Tuner::fail(Status s, const std::string& msg) {
    error_ = msg;
    return s;
}

bool Tuner::inBand(Band b, uint16_t f) const {
    return b == Band::kFm ? (f >= region_.fmMin && f <= region_.fmMax) : (f >= region_.amMin && f <= region_.amMax);
}

Status Tuner::lines() {
    // Cold sequence: reset held, power off; power and antenna on; reset held
    // with power on; reset released.
    if (!control_.setReset(true) || !control_.setPower(false))
        return fail(Status::kNoControl, control_.lastError());
    clock_.sleepMs(timings_.offSettle);
    if (!control_.setPower(true) || !control_.setAntenna(true))
        return fail(Status::kNoControl, control_.lastError());
    clock_.sleepMs(timings_.powerSettle);
    clock_.sleepMs(timings_.resetHold);
    if (!control_.setReset(false)) return fail(Status::kNoControl, control_.lastError());
    clock_.sleepMs(timings_.resetRelease);
    return Status::kOk;
}

Status Tuner::uploadBlock(uint16_t control, const std::vector<uint8_t>& data) {
    auto ctl = [&](uint16_t w) {
        return cmd_.raw({boot::kControl, static_cast<uint8_t>(w >> 8), static_cast<uint8_t>(w & 0xFF)});
    };
    if (!ctl(boot::kControlIdle) || !ctl(control)) return fail(Status::kI2cError, cmd_.transport().lastError());
    for (size_t off = 0; off < data.size(); off += boot::kChunk) {
        size_t n = std::min(boot::kChunk, data.size() - off);
        std::vector<uint8_t> chunk;
        chunk.reserve(n + 1);
        chunk.push_back(boot::kData);
        chunk.insert(chunk.end(), data.begin() + off, data.begin() + off + n);
        if (!cmd_.raw(chunk)) return fail(Status::kI2cError, cmd_.transport().lastError());
    }
    return Status::kOk;
}

Status Tuner::bootChip() {
    uint16_t op = 0;
    std::vector<uint16_t> w;
    if (!cmd_.query(Module::kAppl, cmd::kGetOperationStatus, 1, w))
        return fail(Status::kNoChip, "no answer from tuner: " + cmd_.transport().lastError());
    op = w[0];

    // Pick the patch version from the chip ID if the boot loader reports one.
    int version = kDefaultPatchVersion;
    if (cmd_.query(Module::kAppl, cmd::kGetIdentification, 3, w) && (w[1] | w[2]) != 0) {
        version = chipPatchVersion(w[1], w[2]);
    }

    PatchSet set;
    std::string perr;
    if (!patches_.load(version, set, perr)) return fail(Status::kNoPatch, perr);
    if (set.patch.empty()) return fail(Status::kNoPatch, "empty patch for version " + std::to_string(version));
    patchVersion_ = version;
    (void)op;

    Status s = uploadBlock(boot::kControlPatch, set.patch);
    if (s != Status::kOk) return s;
    if (!set.lut.empty()) {
        s = uploadBlock(boot::kControlLut, set.lut);
        if (s != Status::kOk) return s;
    }
    if (!cmd_.raw({boot::kControl, 0x00, 0x00}) || !cmd_.raw({boot::kStart, 0x00, 0x01}))
        return fail(Status::kI2cError, cmd_.transport().lastError());
    clock_.sleepMs(timings_.firmwareStart);

    if (!cmd_.query(Module::kAppl, cmd::kGetOperationStatus, 1, w))
        return fail(Status::kI2cError, cmd_.transport().lastError());
    if (w[0] == 0) return fail(Status::kNoPatch, "tuner still in boot state after patch");

    const uint32_t hz = refClock_.hz;
    if (!cmd_.send(Module::kAppl, cmd::kSetReferenceClock,
                   {static_cast<uint16_t>(hz >> 16), static_cast<uint16_t>(hz & 0xFFFF), refClock_.type}))
        return fail(Status::kI2cError, cmd_.transport().lastError());
    if (!cmd_.send(Module::kAppl, cmd::kActivate, {1})) return fail(Status::kI2cError, cmd_.transport().lastError());
    clock_.sleepMs(timings_.activate);

    for (const auto& st : bootSettings_) {
        if (!cmd_.send(st.module, st.command, st.params)) return fail(Status::kI2cError, cmd_.transport().lastError());
    }
    return applyRegion();
}

Status Tuner::applyRegion() {
    uint16_t tc = region_.deemphasisUs == 75 ? 750 : 500;  // 0.1 us
    if (!cmd_.send(Module::kFm, cmd::kSetDeemphasis, {tc}) ||
        !cmd_.send(Module::kFm, cmd::kSetRds, {1, 1, 0}) ||       // standard RDS processing, restart, polled
        !cmd_.send(Module::kAudio, cmd::kSetInput, {0}))          // radio as audio input
        return fail(Status::kI2cError, cmd_.transport().lastError());
    return Status::kOk;
}

Status Tuner::powerUp() {
    powered_ = false;
    Status s = lines();
    if (s != Status::kOk) return s;
    s = bootChip();
    if (s != Status::kOk) return s;
    powered_ = true;
    error_.clear();
    return Status::kOk;
}

Status Tuner::recover() {
    powered_ = false;
    if (!control_.setPower(false)) return fail(Status::kNoControl, control_.lastError());
    clock_.sleepMs(timings_.recoverOff);
    if (!control_.setPower(true)) return fail(Status::kNoControl, control_.lastError());
    clock_.sleepMs(timings_.recoverOn);
    Status s = bootChip();
    if (s != Status::kOk) return s;
    powered_ = true;
    if (freq_ != 0) return tune(band_, freq_);
    return Status::kOk;
}

Status Tuner::powerDown() {
    if (powered_) cmd_.send(Module::kAudio, cmd::kSetMute, {1});  // best effort
    powered_ = false;
    bool ok = control_.setAntenna(false) && control_.setPower(false) && control_.setReset(true);
    return ok ? Status::kOk : fail(Status::kNoControl, control_.lastError());
}

Status Tuner::tune(Band band, uint16_t freq, TuneMode mode) {
    if (!powered_) return fail(Status::kNotPowered, "tuner not powered");
    if (!inBand(band, freq)) return fail(Status::kInvalidArgument, "frequency outside band");
    Module m = band == Band::kFm ? Module::kFm : Module::kAm;
    if (!cmd_.send(m, cmd::kTuneTo, {static_cast<uint16_t>(mode), freq}))
        return fail(Status::kI2cError, cmd_.transport().lastError());
    band_ = band;
    freq_ = freq;
    return Status::kOk;
}

Status Tuner::step(bool up) {
    uint16_t lo = band_ == Band::kFm ? region_.fmMin : region_.amMin;
    uint16_t hi = band_ == Band::kFm ? region_.fmMax : region_.amMax;
    uint16_t st = band_ == Band::kFm ? region_.fmStep : region_.amStep;
    int f = freq_ == 0 ? lo : freq_;
    f += up ? st : -st;
    if (f > hi) f = lo;
    if (f < lo) f = hi;
    return tune(band_, static_cast<uint16_t>(f));
}

Status Tuner::seek(bool up, const SeekThresholds& th, uint16_t* found) {
    if (!powered_) return fail(Status::kNotPowered, "tuner not powered");
    uint16_t lo = band_ == Band::kFm ? region_.fmMin : region_.amMin;
    uint16_t hi = band_ == Band::kFm ? region_.fmMax : region_.amMax;
    uint16_t st = band_ == Band::kFm ? region_.fmStep : region_.amStep;
    const uint16_t start = freq_ == 0 ? lo : freq_;
    int f = start;
    const int steps = (hi - lo) / st + 1;
    for (int i = 0; i < steps; ++i) {
        f += up ? st : -st;
        if (f > hi) f = lo;
        if (f < lo) f = hi;
        if (f == start) break;
        Status s = tune(band_, static_cast<uint16_t>(f), TuneMode::kSearch);
        if (s != Status::kOk) return s;
        clock_.sleepMs(th.settleMs);
        Quality q;
        s = quality(q);
        if (s != Status::kOk) return s;
        if (q.levelTenthDbuv >= th.minLevelTenthDbuv && q.usnTenthPct <= th.maxUsnTenthPct &&
            q.wamTenthPct <= th.maxWamTenthPct && std::abs(q.offsetTenthKhz) <= th.maxOffsetTenthKhz) {
            if (found) *found = static_cast<uint16_t>(f);
            return tune(band_, static_cast<uint16_t>(f));
        }
    }
    if (found) *found = start;
    return tune(band_, start);
}

Status Tuner::quality(Quality& out) {
    if (!powered_) return fail(Status::kNotPowered, "tuner not powered");
    std::vector<uint16_t> w;
    if (!cmd_.query(bandModule(), cmd::kGetQualityData, 7, w))
        return fail(Status::kI2cError, cmd_.transport().lastError());
    out.valid = true;
    out.status = w[0];
    out.levelTenthDbuv = static_cast<int16_t>(w[1]);
    out.usnTenthPct = w[2];
    out.wamTenthPct = w[3];
    out.offsetTenthKhz = static_cast<int16_t>(w[4]);
    out.bandwidthTenthKhz = w[5];
    out.modulationTenthPct = w[6];
    return Status::kOk;
}

Status Tuner::readRds(RdsBlocks& out, bool& ready) {
    ready = false;
    if (!powered_) return fail(Status::kNotPowered, "tuner not powered");
    if (band_ != Band::kFm) return Status::kOk;
    std::vector<uint16_t> w;
    if (!cmd_.query(Module::kFm, cmd::kGetRdsData, 6, w))
        return fail(Status::kI2cError, cmd_.transport().lastError());
    // Status bit 15: a new group is available (inference from open drivers).
    if (!(w[0] & 0x8000)) return Status::kOk;
    for (int i = 0; i < 4; ++i) {
        out.block[i] = w[1 + i];
        out.error[i] = static_cast<uint8_t>((w[5] >> (14 - 2 * i)) & 0x3);
    }
    ready = true;
    return Status::kOk;
}

Status Tuner::setMute(bool muted) {
    if (!powered_) return fail(Status::kNotPowered, "tuner not powered");
    if (!cmd_.send(Module::kAudio, cmd::kSetMute, {static_cast<uint16_t>(muted ? 1 : 0)}))
        return fail(Status::kI2cError, cmd_.transport().lastError());
    return Status::kOk;
}

Status Tuner::setVolume(int16_t tenthDb) {
    if (!powered_) return fail(Status::kNotPowered, "tuner not powered");
    if (tenthDb < -599 || tenthDb > 240) return fail(Status::kInvalidArgument, "volume out of range");
    if (!cmd_.send(Module::kAudio, cmd::kSetVolume, {static_cast<uint16_t>(tenthDb)}))
        return fail(Status::kI2cError, cmd_.transport().lastError());
    return Status::kOk;
}

Status Tuner::attach(Band band) {
    powered_ = false;
    uint16_t op = 0;
    Status s = operationStatus(op);
    if (s != Status::kOk) return fail(Status::kNoChip, "no answer from tuner: " + error_);
    if (op < 2) return fail(Status::kNotPowered, "tuner not active (operation status " + std::to_string(op) + ")");
    band_ = band;
    powered_ = true;
    error_.clear();
    return Status::kOk;
}

Status Tuner::identify(Identification& out) {
    std::vector<uint16_t> w;
    if (!cmd_.query(Module::kAppl, cmd::kGetIdentification, 3, w))
        return fail(Status::kI2cError, cmd_.transport().lastError());
    out.device = w[0];
    out.hwVersion = w[1];
    out.swVersion = w[2];
    return Status::kOk;
}

Status Tuner::operationStatus(uint16_t& out) {
    std::vector<uint16_t> w;
    if (!cmd_.query(Module::kAppl, cmd::kGetOperationStatus, 1, w))
        return fail(Status::kI2cError, cmd_.transport().lastError());
    out = w[0];
    return Status::kOk;
}

}  // namespace tef668x
