// SPDX-License-Identifier: Apache-2.0
#include <gtest/gtest.h>

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <string>
#include <unistd.h>

#include "fakes.h"
#include "tef668x/file_patch.h"
#include "tef668x/tuner.h"

using namespace tef668x;
using namespace tef668x::test;

namespace {

// Temporary directory with synthetic files (not a real patch).
struct TempDir {
    std::string path;
    TempDir() {
        const char* base = std::getenv("TMPDIR");
        std::string tmpl = std::string(base && *base ? base : "/tmp") + "/tef668x-test-XXXXXX";
        std::vector<char> buf(tmpl.begin(), tmpl.end());
        buf.push_back('\0');
        char* p = ::mkdtemp(buf.data());
        if (p) path = p;
    }
    ~TempDir() {
        for (const auto& f : files) std::remove(f.c_str());
        ::rmdir(path.c_str());
    }
    void write(const std::string& name, const std::vector<uint8_t>& data) {
        std::string f = path + "/" + name;
        std::ofstream o(f, std::ios::binary);
        o.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
        files.push_back(f);
    }
    std::vector<std::string> files;
};

}  // namespace

TEST(DirectoryPatch, LoadsPatchAndLut) {
    TempDir d;
    ASSERT_FALSE(d.path.empty());
    d.write("102.patch", std::vector<uint8_t>(30, 0xA1));
    d.write("102.lut", std::vector<uint8_t>(5, 0xB2));
    DirectoryPatchProvider p(d.path);
    PatchSet s;
    std::string e;
    ASSERT_TRUE(p.load(102, s, e)) << e;
    EXPECT_EQ(s.version, 102);
    EXPECT_EQ(s.patch, std::vector<uint8_t>(30, 0xA1));
    EXPECT_EQ(s.lut, std::vector<uint8_t>(5, 0xB2));
}

TEST(DirectoryPatch, LutOptional) {
    TempDir d;
    d.write("205.patch", {1, 2, 3});
    DirectoryPatchProvider p(d.path);
    PatchSet s;
    std::string e;
    ASSERT_TRUE(p.load(205, s, e)) << e;
    EXPECT_TRUE(s.lut.empty());
}

TEST(DirectoryPatch, MissingEmptyAndTooLarge) {
    TempDir d;
    d.write("102.patch", {});
    d.write("205.patch", std::vector<uint8_t>(DirectoryPatchProvider::kMaxFileBytes + 1, 0));
    DirectoryPatchProvider p(d.path);
    PatchSet s;
    std::string e;
    EXPECT_FALSE(p.load(999, s, e));
    EXPECT_NE(e.find("no patch for version 999"), std::string::npos) << e;
    EXPECT_FALSE(p.load(102, s, e));
    EXPECT_NE(e.find("empty"), std::string::npos) << e;
    EXPECT_FALSE(p.load(205, s, e));
    EXPECT_NE(e.find("larger"), std::string::npos) << e;
}

TEST(DirectoryPatch, DrivesTunerBoot) {
    TempDir d;
    d.write("102.patch", std::vector<uint8_t>(50, 0x11));
    FakeTef chip;
    FakeControl control;
    FakeClock clock;
    DirectoryPatchProvider p(d.path);
    Tuner t(chip, control, p, clock);
    ASSERT_EQ(t.powerUp(), Status::kOk) << t.lastError();
    EXPECT_EQ(t.patchVersion(), 102);
}

TEST(TunerAttach, AdoptsActiveChipWithoutTouchingLines) {
    FakeTef chip;
    FakeControl control;
    FakeClock clock;
    MemoryPatches patches;
    Tuner t(chip, control, patches, clock);
    chip.opStatus = 2;
    ASSERT_EQ(t.attach(), Status::kOk) << t.lastError();
    EXPECT_TRUE(t.isPowered());
    EXPECT_TRUE(control.log.empty());
    EXPECT_TRUE(patches.requested.empty());
    EXPECT_EQ(t.tune(Band::kFm, 9810), Status::kOk);
}

TEST(TunerAttach, RefusesChipInBootOrIdle) {
    FakeTef chip;
    FakeControl control;
    FakeClock clock;
    MemoryPatches patches;
    Tuner t(chip, control, patches, clock);
    chip.opStatus = 0;
    EXPECT_EQ(t.attach(), Status::kNotPowered);
    chip.opStatus = 1;
    EXPECT_EQ(t.attach(), Status::kNotPowered);
    EXPECT_FALSE(t.isPowered());
    chip.present = false;
    EXPECT_EQ(t.attach(), Status::kNoChip);
}
