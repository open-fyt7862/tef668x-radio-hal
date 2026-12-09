// SPDX-License-Identifier: Apache-2.0
#include <gtest/gtest.h>

#include "fakes.h"
#include "tef668x/radio_core.h"

using namespace tef668x;
using namespace tef668x::test;

namespace {

struct Events : RadioListener {
    std::vector<std::pair<HalResult, uint32_t>> failures;
    std::vector<ProgramState> programs;
    std::vector<KeyValue> params;
    void onTuneFailed(HalResult r, uint32_t khz) override { failures.emplace_back(r, khz); }
    void onProgramChanged(const ProgramState& s) override { programs.push_back(s); }
    void onParametersUpdated(const std::vector<KeyValue>& p) override {
        params.insert(params.end(), p.begin(), p.end());
    }
};

struct Rig {
    FakeTef chip;
    FakeControl control;
    FakeClock clock;
    MemoryPatches patches;
    Tuner tuner{chip, control, patches, clock};
    Events events;
    int64_t now = 1000;
    RadioCore core{tuner, events, [this] { return now; }};
    Rig() {
        patches.sets[102] = {102, std::vector<uint8_t>(50, 0x11), {}};
        strong();
    }
    void strong() { chip.answers[{32, 129}] = {0, 400, 10, 10, 0, 1000, 500}; }
    void weak() { chip.answers[{32, 129}] = {0, 50, 10, 10, 0, 1000, 500}; }
    // One RDS group 0A carrying PS segment `seg` (chars c0, c1), PI 0x1234, PTY 10, TP.
    void psGroup(int seg, char c0, char c1) {
        uint16_t b = static_cast<uint16_t>((0 << 12) | (1 << 10) | (10 << 5) | (1 << 3) | seg);
        uint16_t d = static_cast<uint16_t>((c0 << 8) | c1);
        chip.rdsQueue.insert(chip.rdsQueue.end(), {0x8000, 0x1234, b, 0xE0CD, d, 0});
    }
    int powerUps() const {
        int n = 0;
        for (const auto& l : control.log) n += l == "power=1";
        return n;
    }
};

}  // namespace

TEST(RadioCore, RegisteringNeedsNoHardware) {
    Rig r;
    EXPECT_TRUE(r.chip.writes.empty());
    EXPECT_TRUE(r.control.log.empty());
    EXPECT_EQ(r.core.regionName(), "EUROPE");
}

TEST(RadioCore, BandRangesInKhz) {
    Rig r;
    auto ranges = r.core.bandRanges();
    ASSERT_EQ(ranges.size(), 2u);
    EXPECT_EQ(ranges[0].lowerKhz, 522u);
    EXPECT_EQ(ranges[0].spacingKhz, 9u);
    EXPECT_EQ(ranges[1].lowerKhz, 87500u);
    EXPECT_EQ(ranges[1].upperKhz, 108000u);
    EXPECT_EQ(ranges[1].spacingKhz, 100u);
    EXPECT_EQ(r.core.deemphasisFlags(), 1);
    EXPECT_EQ(r.core.rdsFlags(), 1);
}

TEST(RadioCore, CheckTuneValidatesBandAndRaster) {
    Rig r;
    EXPECT_EQ(r.core.checkTune(101100), HalResult::kOk);
    EXPECT_EQ(r.core.checkTune(101150), HalResult::kInvalidArguments);
    EXPECT_EQ(r.core.checkTune(1008), HalResult::kOk);  // 522 + 54 * 9
    EXPECT_EQ(r.core.checkTune(1010), HalResult::kInvalidArguments);
    EXPECT_EQ(r.core.checkTune(50000), HalResult::kNotSupported);
}

TEST(RadioCore, FirstTunePowersUpLazilyAndReportsProgram) {
    Rig r;
    r.core.tune(101100);
    EXPECT_EQ(r.powerUps(), 1);
    ASSERT_TRUE(r.events.failures.empty());
    ASSERT_EQ(r.events.programs.size(), 1u);
    EXPECT_EQ(r.events.programs[0].freqKhz, 101100u);
    EXPECT_FALSE(r.events.programs[0].am);
    EXPECT_TRUE(r.events.programs[0].tunable);
    EXPECT_EQ(r.events.programs[0].signalQuality, 66);  // 40 dBuV
    r.core.tune(98000);
    EXPECT_EQ(r.powerUps(), 1);  // already powered
    EXPECT_EQ(r.tuner.frequency(), 9800);
}

TEST(RadioCore, AmTuneUsesAmBand) {
    Rig r;
    r.core.tune(999);
    ASSERT_EQ(r.events.programs.size(), 1u);
    EXPECT_TRUE(r.events.programs[0].am);
    EXPECT_EQ(r.tuner.band(), Band::kAm);
    EXPECT_EQ(r.tuner.frequency(), 999);
}

TEST(RadioCore, MissingPatchFailsTuneAndSetsStatus) {
    Rig r;
    r.patches.sets.clear();
    r.core.tune(101100);
    ASSERT_EQ(r.events.failures.size(), 1u);
    EXPECT_EQ(r.events.failures[0].first, HalResult::kInternalError);
    EXPECT_EQ(r.events.failures[0].second, 101100u);
    EXPECT_EQ(r.core.status(), Status::kNoPatch);
    EXPECT_FALSE(r.tuner.isPowered());
    EXPECT_TRUE(r.control.state.resetAsserted);  // lines left off
    ASSERT_FALSE(r.events.params.empty());
    EXPECT_EQ(r.events.params.back(), (KeyValue{"tef668x.status", "no_patch"}));
    auto p = r.core.getParameters({"tef668x.status", "tef668x.power"});
    EXPECT_EQ(p[0].value, "no_patch");
    EXPECT_EQ(p[1].value, "0");
}

TEST(RadioCore, InvalidFrequencyOnWorkerIsRejected) {
    Rig r;
    r.core.tune(50000);
    ASSERT_EQ(r.events.failures.size(), 1u);
    EXPECT_EQ(r.events.failures[0].first, HalResult::kInvalidArguments);
    EXPECT_EQ(r.powerUps(), 0);
}

TEST(RadioCore, SeekWithNoStationReportsTimeout) {
    Rig r;
    r.core.tune(100000);
    r.weak();
    r.core.seek(true);
    ASSERT_EQ(r.events.failures.size(), 1u);
    EXPECT_EQ(r.events.failures[0].first, HalResult::kTimeout);
    EXPECT_EQ(r.tuner.frequency(), 10000);  // start restored
}

TEST(RadioCore, SeekFindsNextStation) {
    Rig r;
    r.core.tune(100000);
    r.core.seek(true);
    EXPECT_TRUE(r.events.failures.empty());
    EXPECT_EQ(r.events.programs.back().freqKhz, 100100u);
}

TEST(RadioCore, SeekBeforeAnyTuneStartsAtBottomOfFm) {
    Rig r;
    r.core.seek(true);
    EXPECT_EQ(r.powerUps(), 1);
    EXPECT_EQ(r.events.programs.back().freqKhz, 87600u);
}

TEST(RadioCore, StepMovesOneChannel) {
    Rig r;
    r.core.tune(100000);
    r.core.step(false);
    EXPECT_EQ(r.events.programs.back().freqKhz, 99900u);
}

TEST(RadioCore, PollDecodesRdsAndReportsOnlyChanges) {
    Rig r;
    r.core.tune(101100);
    r.psGroup(0, 'R', 'A');
    r.psGroup(1, 'D', 'I');
    r.psGroup(2, 'O', ' ');
    r.psGroup(3, '1', ' ');
    r.core.poll();
    ASSERT_EQ(r.events.programs.size(), 2u);
    const ProgramState& p = r.events.programs.back();
    EXPECT_EQ(p.ps, "RADIO 1 ");
    ASSERT_TRUE(p.pi.has_value());
    EXPECT_EQ(*p.pi, 0x1234);
    EXPECT_EQ(p.pty, 10);
    EXPECT_TRUE(p.tp);
    r.core.poll();  // nothing new
    EXPECT_EQ(r.events.programs.size(), 2u);
}

TEST(RadioCore, SmallQualityChangesAreNotReported) {
    Rig r;
    r.core.tune(101100);
    r.chip.answers[{32, 129}] = {0, 410, 10, 10, 0, 1000, 500};  // +1 dB
    r.core.poll();
    EXPECT_EQ(r.events.programs.size(), 1u);
    r.chip.answers[{32, 129}] = {0, 550, 10, 10, 0, 1000, 500};  // +15 dB
    r.core.poll();
    ASSERT_EQ(r.events.programs.size(), 2u);
    EXPECT_EQ(r.events.programs.back().signalQuality, 91);
}

TEST(RadioCore, TuneClearsRds) {
    Rig r;
    r.core.tune(101100);
    for (int s = 0; s < 4; ++s) r.psGroup(s, 'A', 'B');
    r.core.poll();
    EXPECT_FALSE(r.events.programs.back().ps.empty());
    r.core.tune(98000);
    EXPECT_TRUE(r.events.programs.back().ps.empty());
    EXPECT_FALSE(r.events.programs.back().pi.has_value());
}

TEST(RadioCore, IdleTimeoutPowersDown) {
    Rig r;
    r.core.tune(101100);
    r.now += 179000;
    r.core.poll();
    EXPECT_TRUE(r.tuner.isPowered());
    r.core.setParameters({{"tef668x.power", "1"}});  // keep-alive
    r.now += 179000;
    r.core.poll();
    EXPECT_TRUE(r.tuner.isPowered());
    r.now += 1000;
    r.core.poll();
    EXPECT_FALSE(r.tuner.isPowered());
    EXPECT_EQ(r.events.params.back(), (KeyValue{"tef668x.power", "0"}));
    r.core.tune(101100);  // powers up again on demand
    EXPECT_EQ(r.powerUps(), 2);
}

TEST(RadioCore, PowerZeroPowersDownAndKeepAliveDoesNotPowerUp) {
    Rig r;
    auto acc = r.core.setParameters({{"tef668x.power", "1"}});
    ASSERT_EQ(acc.size(), 1u);
    EXPECT_EQ(r.powerUps(), 0);
    r.core.tune(101100);
    acc = r.core.setParameters({{"tef668x.power", "0"}, {"tef668x.status", "ok"}, {"other", "x"}});
    ASSERT_EQ(acc.size(), 1u);  // status is read-only, unknown keys ignored
    EXPECT_FALSE(r.tuner.isPowered());
    EXPECT_TRUE(r.control.state.resetAsserted);
}

TEST(RadioCore, RegionChangeReappliesAndKeepsFrequency) {
    Rig r;
    r.core.tune(101100);
    auto acc = r.core.setParameters({{"tef668x.region", "ITU2"}});
    ASSERT_EQ(acc.size(), 1u);
    EXPECT_EQ(r.core.regionName(), "ITU2");
    EXPECT_EQ(r.core.deemphasisFlags(), 2);
    EXPECT_EQ(r.core.rdsFlags(), 2);
    EXPECT_EQ(r.powerUps(), 2);  // booted again for de-emphasis
    EXPECT_EQ(r.events.programs.back().freqKhz, 101100u);
    EXPECT_TRUE(r.events.programs.back().rbds);
}

TEST(RadioCore, RegionChangeMovesOffMissingFrequency) {
    Rig r;
    r.core.tune(101100);
    r.core.setParameters({{"tef668x.region", "JAPAN"}});
    EXPECT_EQ(r.events.programs.back().freqKhz, 76000u);
    EXPECT_EQ(r.core.rdsFlags(), 0);
}

TEST(RadioCore, UnknownRegionIsRejected) {
    Rig r;
    EXPECT_TRUE(r.core.setParameters({{"tef668x.region", "MARS"}}).empty());
    EXPECT_EQ(r.core.getParameters({"tef668x.region"})[0].value, "EUROPE");
}

TEST(RadioCore, AmericasUses200KhzRaster) {
    Rig r;
    r.core.setParameters({{"tef668x.region", "AMERICAS"}});
    EXPECT_EQ(r.core.checkTune(101100), HalResult::kOk);
    EXPECT_EQ(r.core.checkTune(101200), HalResult::kInvalidArguments);
    EXPECT_EQ(r.powerUps(), 0);  // not powered: nothing to re-apply
}

TEST(RadioCore, ReleasePowersDown) {
    Rig r;
    r.core.tune(101100);
    r.core.release();
    EXPECT_FALSE(r.tuner.isPowered());
}

TEST(RadioCore, FormatsRdsClock) {
    RdsClock c{2026, 12, 9, 6, 5, -10};
    EXPECT_EQ(formatRdsClock(c), "2026-12-09T06:05Z-05:00");
    c.offsetHalfHours = 11;
    EXPECT_EQ(formatRdsClock(c), "2026-12-09T06:05Z+05:30");
}

TEST(RadioCore, SignalQualityScale) {
    EXPECT_EQ(signalQualityFromLevel(-50), 0);
    EXPECT_EQ(signalQualityFromLevel(300), 50);
    EXPECT_EQ(signalQualityFromLevel(700), 100);
}
