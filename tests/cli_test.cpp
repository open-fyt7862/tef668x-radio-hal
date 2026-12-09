// SPDX-License-Identifier: Apache-2.0
#include <gtest/gtest.h>

#include "cli.h"

using namespace tef668x;
using namespace tef668x::cli;

TEST(CliFrequency, FmAndAm) {
    Band b;
    uint16_t f;
    std::string e;
    ASSERT_TRUE(parseFrequency("98.1", b, f, e));
    EXPECT_EQ(b, Band::kFm);
    EXPECT_EQ(f, 9810);
    ASSERT_TRUE(parseFrequency("fm:87.55", b, f, e));
    EXPECT_EQ(f, 8755);
    ASSERT_TRUE(parseFrequency("fm:100", b, f, e));
    EXPECT_EQ(f, 10000);
    ASSERT_TRUE(parseFrequency("1000", b, f, e));
    EXPECT_EQ(b, Band::kAm);
    EXPECT_EQ(f, 1000);
    ASSERT_TRUE(parseFrequency("am:531", b, f, e));
    EXPECT_EQ(f, 531);
}

TEST(CliFrequency, Rejects) {
    Band b;
    uint16_t f;
    std::string e;
    for (const char* s : {"", "abc", "98.123", "120.0", "63.9", "1.2.3", "am:98.1", "-98.1", "50", "fm:"}) {
        EXPECT_FALSE(parseFrequency(s, b, f, e)) << s;
    }
}

TEST(CliParse, OptionsAndCommandSequence) {
    Parsed p;
    std::string e;
    ASSERT_TRUE(parse({"--dev", "/dev/i2c-1", "--control", "none", "--patch-dir", "/x", "--region", "us",
                       "--clock", "12000000", "--timing", "reset_hold=500", "up", "tune", "98.1", "seek", "up",
                       "quality", "rds", "5", "mute", "off", "volume", "-6.5", "down"},
                      p, e))
        << e;
    EXPECT_EQ(p.options.device, "/dev/i2c-1");
    EXPECT_EQ(p.options.control, "none");
    EXPECT_EQ(p.options.patchDir, "/x");
    EXPECT_EQ(p.options.region, "us");
    EXPECT_EQ(p.options.clockHz, 12000000u);
    EXPECT_EQ(p.options.timings.resetHold, 500);
    EXPECT_EQ(p.options.timings.offSettle, 700);
    ASSERT_EQ(p.commands.size(), 8u);
    EXPECT_EQ(p.commands[0].op, Op::kUp);
    EXPECT_EQ(p.commands[1].op, Op::kTune);
    EXPECT_EQ(p.commands[1].freq, 9810);
    EXPECT_EQ(p.commands[2].op, Op::kSeek);
    EXPECT_TRUE(p.commands[2].flag);
    EXPECT_EQ(p.commands[4].value, 5);
    EXPECT_FALSE(p.commands[5].flag);
    EXPECT_EQ(p.commands[6].value, -65);
    EXPECT_EQ(p.commands[7].op, Op::kDown);
}

TEST(CliParse, Errors) {
    Parsed p;
    std::string e;
    EXPECT_FALSE(parse({}, p, e));
    EXPECT_FALSE(parse({"--dev"}, p, e));
    EXPECT_FALSE(parse({"--bogus", "up"}, p, e));
    EXPECT_FALSE(parse({"--timing", "nope=5", "up"}, p, e));
    EXPECT_FALSE(parse({"--timing", "activate=99999", "up"}, p, e));
    EXPECT_FALSE(parse({"--clock", "5", "up"}, p, e));
    EXPECT_FALSE(parse({"--region", "jp", "up"}, p, e));
    EXPECT_FALSE(parse({"tune"}, p, e));
    EXPECT_FALSE(parse({"seek", "left"}, p, e));
    EXPECT_FALSE(parse({"rds", "0"}, p, e));
    EXPECT_FALSE(parse({"volume", "30"}, p, e));
    EXPECT_FALSE(parse({"volume", "-60"}, p, e));
    EXPECT_FALSE(parse({"dance"}, p, e));
    // No option takes an I2C address.
    EXPECT_FALSE(parse({"--addr", "0x40", "id"}, p, e));
}

TEST(CliParse, Help) {
    Parsed p;
    std::string e;
    ASSERT_TRUE(parse({"--help"}, p, e));
    EXPECT_TRUE(p.help);
}

TEST(CliRegion, Us) {
    RegionConfig r = regionFor("us");
    EXPECT_EQ(r.deemphasisUs, 75);
    EXPECT_EQ(r.fmStep, 20);
    EXPECT_TRUE(r.rbds);
    EXPECT_EQ(regionFor("eu").deemphasisUs, 50);
}

TEST(CliParse, PatchModuleOption) {
    Parsed p;
    std::string e;
    ASSERT_TRUE(parse({"--patch-module", "/mnt/vendor/socko/m.ko", "up"}, p, e)) << e;
    EXPECT_EQ(p.options.patchModule, "/mnt/vendor/socko/m.ko");
    EXPECT_FALSE(parse({"--patch-module", "/a.ko", "--patch-dir", "/x", "up"}, p, e));
    EXPECT_NE(e.find("exclude"), std::string::npos);
    EXPECT_FALSE(parse({"--patch-module"}, p, e));
}
