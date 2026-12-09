// SPDX-License-Identifier: Apache-2.0
// The I2C rule: only I2C_FUNCS and one I2C_SLAVE(0x64), no other ioctl, no
// combined transfers, for the whole life of a tuner session.
#include <gtest/gtest.h>

#include "fakes.h"
#include "tef668x/tuner.h"

using namespace tef668x;
using namespace tef668x::test;

namespace {

void expectOnlyAllowedIoctls(const FakeSyscalls& sys) {
    int slaveCalls = 0;
    for (const auto& io : sys.ioctls) {
        if (io.request == LinuxI2cTransport::kI2cSlave) {
            ++slaveCalls;
            EXPECT_EQ(io.arg, kTunerAddress) << "I2C_SLAVE to another address";
        } else {
            EXPECT_EQ(io.request, LinuxI2cTransport::kI2cFuncs) << "forbidden ioctl 0x" << std::hex << io.request;
        }
    }
    EXPECT_EQ(slaveCalls, 1);
}

}  // namespace

TEST(LinuxI2cTransport, OpenSetsAddressOnceAndChecksFuncs) {
    FakeSyscalls sys;
    LinuxI2cTransport t(sys);
    ASSERT_TRUE(t.open("/dev/i2c-4"));
    EXPECT_EQ(sys.openedPath, "/dev/i2c-4");
    ASSERT_EQ(sys.ioctls.size(), 2u);
    EXPECT_EQ(sys.ioctls[0].request, LinuxI2cTransport::kI2cFuncs);
    EXPECT_EQ(sys.ioctls[1].request, LinuxI2cTransport::kI2cSlave);
    EXPECT_EQ(sys.ioctls[1].arg, 0x64u);
    EXPECT_FALSE(t.open("/dev/i2c-4")) << "second open must not issue a second I2C_SLAVE";
    expectOnlyAllowedIoctls(sys);
}

TEST(LinuxI2cTransport, RefusesAdapterWithoutPlainI2c) {
    FakeSyscalls sys;
    sys.funcs = 0;
    LinuxI2cTransport t(sys);
    EXPECT_FALSE(t.open("/dev/i2c-4"));
    EXPECT_FALSE(t.isOpen());
    for (const auto& io : sys.ioctls) EXPECT_NE(io.request, LinuxI2cTransport::kI2cSlave);
}

TEST(LinuxI2cTransport, ReportsOpenFailure) {
    FakeSyscalls sys;
    sys.openFails = true;
    LinuxI2cTransport t(sys);
    EXPECT_FALSE(t.open("/dev/i2c-4"));
    EXPECT_TRUE(sys.ioctls.empty());
}

TEST(LinuxI2cTransport, WholeSessionUsesOnlyAllowedIoctls) {
    FakeSyscalls sys;
    LinuxI2cTransport t(sys);
    ASSERT_TRUE(t.open("/dev/i2c-4"));
    FakeControl control;
    FakeClock clock;
    MemoryPatches patches;
    patches.sets[kDefaultPatchVersion] = {kDefaultPatchVersion, std::vector<uint8_t>(50, 0xAA), {}};
    Tuner tuner(t, control, patches, clock);
    // The fake syscall layer reads zeros, so the chip looks stuck in boot
    // state; the session still exercises open, patch upload and queries.
    tuner.powerUp();
    Quality q;
    tuner.quality(q);
    EXPECT_GT(sys.writes.size(), 3u);
    expectOnlyAllowedIoctls(sys);
}

TEST(LinuxI2cTransport, ReadAndWriteNeedOpen) {
    FakeSyscalls sys;
    LinuxI2cTransport t(sys);
    uint8_t b[2] = {1, 2};
    EXPECT_FALSE(t.write(b, 2));
    EXPECT_FALSE(t.read(b, 2));
    EXPECT_TRUE(sys.writes.empty());
}
