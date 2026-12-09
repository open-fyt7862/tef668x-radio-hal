// SPDX-License-Identifier: Apache-2.0
#include <gtest/gtest.h>

#include "fakes.h"
#include "tef668x/tuner.h"

using namespace tef668x;
using namespace tef668x::test;

namespace {

struct Rig {
    FakeTef chip;
    FakeControl control;
    FakeClock clock;
    MemoryPatches patches;
    Tuner tuner{chip, control, patches, clock};
    Rig() {
        patches.sets[102] = {102, std::vector<uint8_t>(50, 0x11), std::vector<uint8_t>(30, 0x22)};
        patches.sets[205] = {205, std::vector<uint8_t>(10, 0x33), {}};
    }
};

std::vector<uint8_t> bytes(std::initializer_list<int> v) {
    std::vector<uint8_t> out;
    for (int x : v) out.push_back(static_cast<uint8_t>(x));
    return out;
}

}  // namespace

TEST(Commander, EncodesBigEndianWithIndexOne) {
    EXPECT_EQ(Commander::encode(Module::kFm, cmd::kTuneTo, {1, 10110}), bytes({32, 1, 1, 0x00, 0x01, 0x27, 0x7E}));
    EXPECT_EQ(Commander::encode(Module::kAppl, cmd::kGetIdentification, {}), bytes({64, 130, 1}));
}

TEST(Tuner, ColdPowerUpLineSequenceAndTimings) {
    Rig r;
    ASSERT_EQ(r.tuner.powerUp(), Status::kOk) << r.tuner.lastError();
    std::vector<std::string> want = {"reset=1", "power=0", "power=1", "antenna=1", "reset=0"};
    EXPECT_EQ(r.control.log, want);
    // 700 + 100 + 700 + 100 before I2C, then 50 after start and 100 after Activate.
    std::vector<int> sleeps = {700, 100, 700, 100, 50, 100};
    EXPECT_EQ(r.clock.sleeps, sleeps);
    EXPECT_TRUE(r.tuner.isPowered());
}

TEST(Tuner, TimingsAreParameters) {
    Rig r;
    PowerTimings t;
    t.offSettle = 10;
    t.resetHold = 20;
    r.tuner.setTimings(t);
    ASSERT_EQ(r.tuner.powerUp(), Status::kOk);
    EXPECT_EQ(r.clock.sleeps[0], 10);
    EXPECT_EQ(r.clock.sleeps[2], 20);
}

TEST(Tuner, UploadsPatchAndLutInChunks) {
    Rig r;
    ASSERT_EQ(r.tuner.powerUp(), Status::kOk);
    const auto& w = r.chip.writes;
    auto find = [&](const std::vector<uint8_t>& x, size_t from = 0) {
        for (size_t i = from; i < w.size(); ++i)
            if (w[i] == x) return i;
        return w.size();
    };
    size_t patchStart = find(bytes({0x1C, 0x00, 0x74}));
    ASSERT_LT(patchStart, w.size());
    EXPECT_EQ(w[patchStart - 1], bytes({0x1C, 0x00, 0x00}));
    // 50 bytes -> chunks of 24, 24, 2, each prefixed with 0x1B.
    ASSERT_EQ(w[patchStart + 1].size(), 25u);
    EXPECT_EQ(w[patchStart + 1][0], 0x1B);
    EXPECT_EQ(w[patchStart + 2].size(), 25u);
    EXPECT_EQ(w[patchStart + 3], bytes({0x1B, 0x11, 0x11}));
    size_t lutStart = find(bytes({0x1C, 0x00, 0x75}), patchStart);
    ASSERT_LT(lutStart, w.size());
    EXPECT_EQ(w[lutStart + 1].size(), 25u);
    EXPECT_EQ(w[lutStart + 2].size(), 7u);
    size_t start = find(bytes({0x14, 0x00, 0x01}), lutStart);
    ASSERT_LT(start, w.size());
    EXPECT_EQ(w[start - 1], bytes({0x1C, 0x00, 0x00}));
}

TEST(Tuner, SendsFourMegahertzReferenceClockThenActivate) {
    Rig r;
    ASSERT_EQ(r.tuner.powerUp(), Status::kOk);
    auto clk = r.chip.commandsFor(64, cmd::kSetReferenceClock);
    ASSERT_EQ(clk.size(), 1u);
    // 4 000 000 = 0x003D0900, type 0.
    EXPECT_EQ(clk[0], bytes({64, 4, 1, 0x00, 0x3D, 0x09, 0x00, 0x00, 0x00}));
    auto act = r.chip.commandsFor(64, cmd::kActivate);
    ASSERT_EQ(act.size(), 1u);
    EXPECT_EQ(act[0], bytes({64, 5, 1, 0x00, 0x01}));
}

TEST(Tuner, PicksPatchByChipIdentification) {
    Rig r;
    r.chip.answers[{64, 130}] = {0x090E, 0x0200, 0x0500};  // 2.05
    ASSERT_EQ(r.tuner.powerUp(), Status::kOk);
    EXPECT_EQ(r.tuner.patchVersion(), 205);
    EXPECT_EQ(r.patches.requested, std::vector<int>{205});
}

TEST(Tuner, OurChipVersionGives102) {
    EXPECT_EQ(chipPatchVersion(0x0100, 0x0200), 102);
    Rig r;
    r.chip.answers[{64, 130}] = {0x090E, 0x0100, 0x0200};
    ASSERT_EQ(r.tuner.powerUp(), Status::kOk);
    EXPECT_EQ(r.tuner.patchVersion(), 102);
}

TEST(Tuner, DefaultsTo102WhenUnidentified) {
    Rig r;
    ASSERT_EQ(r.tuner.powerUp(), Status::kOk);
    EXPECT_EQ(r.patches.requested, std::vector<int>{102});
}

TEST(Tuner, MissingPatchReportsNoPatch) {
    Rig r;
    r.patches.sets.clear();
    EXPECT_EQ(r.tuner.powerUp(), Status::kNoPatch);
    EXPECT_FALSE(r.tuner.isPowered());
    EXPECT_STREQ(statusName(Status::kNoPatch), "no_patch");
}

TEST(Tuner, ChipStuckInBootReportsNoPatch) {
    Rig r;
    r.chip.startWorks = false;
    EXPECT_EQ(r.tuner.powerUp(), Status::kNoPatch);
}

TEST(Tuner, AbsentChipReportsNoChip) {
    Rig r;
    r.chip.present = false;
    EXPECT_EQ(r.tuner.powerUp(), Status::kNoChip);
}

TEST(Tuner, BrokenControlReportsNoControl) {
    Rig r;
    r.control.broken = true;
    EXPECT_EQ(r.tuner.powerUp(), Status::kNoControl);
    EXPECT_TRUE(r.chip.writes.empty()) << "no I2C before the lines are up";
}

TEST(Tuner, AppliesBootSettingsAndRegion) {
    Rig r;
    r.tuner.setBootSettings({{Module::kFm, 39, {1, 2}}});
    RegionConfig reg;
    reg.deemphasisUs = 75;
    r.tuner.setRegion(reg);
    ASSERT_EQ(r.tuner.powerUp(), Status::kOk);
    EXPECT_EQ(r.chip.commandsFor(32, 39).at(0), bytes({32, 39, 1, 0, 1, 0, 2}));
    EXPECT_EQ(r.chip.commandsFor(32, cmd::kSetDeemphasis).at(0), bytes({32, 31, 1, 0x02, 0xEE}));
    EXPECT_EQ(r.chip.commandsFor(32, cmd::kSetRds).size(), 1u);
}

TEST(Tuner, TuneNeedsPowerAndBand) {
    Rig r;
    EXPECT_EQ(r.tuner.tune(Band::kFm, 10110), Status::kNotPowered);
    ASSERT_EQ(r.tuner.powerUp(), Status::kOk);
    EXPECT_EQ(r.tuner.tune(Band::kFm, 12000), Status::kInvalidArgument);
    ASSERT_EQ(r.tuner.tune(Band::kFm, 10110), Status::kOk);
    EXPECT_EQ(r.chip.commandsFor(32, cmd::kTuneTo).back(), bytes({32, 1, 1, 0, 1, 0x27, 0x7E}));
    ASSERT_EQ(r.tuner.tune(Band::kAm, 999), Status::kOk);
    EXPECT_EQ(r.chip.commandsFor(33, cmd::kTuneTo).back(), bytes({33, 1, 1, 0, 1, 0x03, 0xE7}));
}

TEST(Tuner, StepWrapsAroundBand) {
    Rig r;
    ASSERT_EQ(r.tuner.powerUp(), Status::kOk);
    ASSERT_EQ(r.tuner.tune(Band::kFm, 10800), Status::kOk);
    ASSERT_EQ(r.tuner.step(true), Status::kOk);
    EXPECT_EQ(r.tuner.frequency(), 8750);
    ASSERT_EQ(r.tuner.step(false), Status::kOk);
    EXPECT_EQ(r.tuner.frequency(), 10800);
}

TEST(Tuner, QualityDecodesSignedFields) {
    Rig r;
    ASSERT_EQ(r.tuner.powerUp(), Status::kOk);
    ASSERT_EQ(r.tuner.tune(Band::kFm, 10110), Status::kOk);
    r.chip.answers[{32, 129}] = {0x0020, 0xFFF6, 50, 60, 0xFFEC, 1500, 800};
    Quality q;
    ASSERT_EQ(r.tuner.quality(q), Status::kOk);
    EXPECT_EQ(q.levelTenthDbuv, -10);
    EXPECT_EQ(q.usnTenthPct, 50);
    EXPECT_EQ(q.wamTenthPct, 60);
    EXPECT_EQ(q.offsetTenthKhz, -20);
    EXPECT_EQ(q.bandwidthTenthKhz, 1500);
}

TEST(Tuner, SeekStopsOnGoodStationOrRestoresStart) {
    Rig r;
    ASSERT_EQ(r.tuner.powerUp(), Status::kOk);
    ASSERT_EQ(r.tuner.tune(Band::kFm, 10000), Status::kOk);
    r.chip.answers[{32, 129}] = {0, 400, 10, 10, 0, 1000, 500};  // strong everywhere
    uint16_t found = 0;
    ASSERT_EQ(r.tuner.seek(true, {}, &found), Status::kOk);
    EXPECT_EQ(found, 10010);
    EXPECT_EQ(r.tuner.frequency(), 10010);

    r.chip.answers[{32, 129}] = {0, 50, 10, 10, 0, 1000, 500};  // weak everywhere
    ASSERT_EQ(r.tuner.seek(false, {}, &found), Status::kOk);
    EXPECT_EQ(found, 10010);
    EXPECT_EQ(r.tuner.frequency(), 10010);
}

TEST(Tuner, ReadRdsSplitsErrorLevels) {
    Rig r;
    ASSERT_EQ(r.tuner.powerUp(), Status::kOk);
    ASSERT_EQ(r.tuner.tune(Band::kFm, 10110), Status::kOk);
    RdsBlocks b;
    bool ready = true;
    r.chip.rdsQueue = {0x0000, 0, 0, 0, 0, 0};
    ASSERT_EQ(r.tuner.readRds(b, ready), Status::kOk);
    EXPECT_FALSE(ready);
    r.chip.rdsQueue = {0x8200, 0x1234, 0x0408, 0xE0CD, 0x4142, 0b0001101100000000};
    ASSERT_EQ(r.tuner.readRds(b, ready), Status::kOk);
    ASSERT_TRUE(ready);
    EXPECT_EQ(b.block[0], 0x1234);
    EXPECT_EQ(b.block[3], 0x4142);
    EXPECT_EQ(b.error[0], 0);
    EXPECT_EQ(b.error[1], 1);
    EXPECT_EQ(b.error[2], 2);
    EXPECT_EQ(b.error[3], 3);
}

TEST(Tuner, RecoverPowerCyclesWithoutResetAndRestoresFrequency) {
    Rig r;
    ASSERT_EQ(r.tuner.powerUp(), Status::kOk);
    ASSERT_EQ(r.tuner.tune(Band::kFm, 9530), Status::kOk);
    r.control.log.clear();
    r.clock.sleeps.clear();
    r.chip.opStatus = 0;
    r.chip.writes.clear();
    ASSERT_EQ(r.tuner.recover(), Status::kOk) << r.tuner.lastError();
    EXPECT_EQ(r.control.log, (std::vector<std::string>{"power=0", "power=1"}));
    EXPECT_EQ(r.clock.sleeps[0], 50);
    EXPECT_EQ(r.clock.sleeps[1], 5);
    EXPECT_EQ(r.chip.commandsFor(32, cmd::kTuneTo).back(), bytes({32, 1, 1, 0, 1, 0x25, 0x3A}));
}

TEST(Tuner, PowerDownMutesThenDropsLines) {
    Rig r;
    ASSERT_EQ(r.tuner.powerUp(), Status::kOk);
    r.control.log.clear();
    ASSERT_EQ(r.tuner.powerDown(), Status::kOk);
    EXPECT_EQ(r.chip.commandsFor(48, cmd::kSetMute).back(), bytes({48, 11, 1, 0, 1}));
    EXPECT_EQ(r.control.log, (std::vector<std::string>{"antenna=0", "power=0", "reset=1"}));
    EXPECT_FALSE(r.tuner.isPowered());
}

TEST(Tuner, VolumeRange) {
    Rig r;
    ASSERT_EQ(r.tuner.powerUp(), Status::kOk);
    EXPECT_EQ(r.tuner.setVolume(-600), Status::kInvalidArgument);
    ASSERT_EQ(r.tuner.setVolume(-100), Status::kOk);
    EXPECT_EQ(r.chip.commandsFor(48, cmd::kSetVolume).back(), bytes({48, 10, 1, 0xFF, 0x9C}));
}
