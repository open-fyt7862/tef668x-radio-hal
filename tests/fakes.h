// SPDX-License-Identifier: Apache-2.0
// Test doubles: a simulated TEF668x on the transport, fake lines, fake clock,
// in-memory patch provider, and a fake syscall layer for the I2C rule.
#pragma once

#include <map>
#include <string>
#include <utility>
#include <vector>

#include "tef668x/patch.h"
#include "tef668x/radio_control.h"
#include "tef668x/transport.h"

namespace tef668x::test {

// Simulated chip. Writes are recorded; reads answer the last [module, cmd]
// written. Operation status follows the boot flow: 0 boot, 1 after the start
// command, 2 after Activate.
class FakeTef : public Transport {
public:
    std::vector<std::vector<uint8_t>> writes;
    std::map<std::pair<uint8_t, uint8_t>, std::vector<uint16_t>> answers;
    uint16_t opStatus = 0;
    bool present = true;
    bool startWorks = true;         // false: chip stays in boot state
    int failWritesAfter = -1;       // >= 0: fail every write after this many
    std::vector<uint16_t> rdsQueue; // words for successive Get_RDS_Data reads

    bool write(const uint8_t* d, size_t n) override {
        if (!present) return false;
        if (failWritesAfter >= 0 && static_cast<int>(writes.size()) >= failWritesAfter) return false;
        writes.emplace_back(d, d + n);
        if (n == 3 && d[0] == 0x14 && d[1] == 0x00 && d[2] == 0x01 && startWorks) opStatus = 1;
        if (n >= 3 && d[0] == 64 && d[1] == 5) opStatus = 2;
        if (n == 3) last_ = {d[0], d[1]};
        return true;
    }
    bool read(uint8_t* d, size_t n) override {
        if (!present) return false;
        std::vector<uint16_t> w;
        if (last_ == std::make_pair<uint8_t, uint8_t>(64, 128)) {
            w = {opStatus};
        } else if (last_ == std::make_pair<uint8_t, uint8_t>(32, 131) && !rdsQueue.empty()) {
            size_t take = std::min<size_t>(6, rdsQueue.size());
            w.assign(rdsQueue.begin(), rdsQueue.begin() + take);
            rdsQueue.erase(rdsQueue.begin(), rdsQueue.begin() + take);
        } else {
            auto it = answers.find(last_);
            if (it != answers.end()) w = it->second;
        }
        for (size_t i = 0; i < n; ++i) {
            uint16_t word = i / 2 < w.size() ? w[i / 2] : 0;
            d[i] = (i % 2 == 0) ? static_cast<uint8_t>(word >> 8) : static_cast<uint8_t>(word & 0xFF);
        }
        return true;
    }
    std::string lastError() const override { return present ? "" : "no ack"; }

    // Writes that look like module commands [module, cmd, 1, ...] for `module`.
    std::vector<std::vector<uint8_t>> commandsFor(uint8_t module, uint8_t cmd) const {
        std::vector<std::vector<uint8_t>> out;
        for (const auto& w : writes)
            if (w.size() >= 3 && w[0] == module && w[1] == cmd && w[2] == 1) out.push_back(w);
        return out;
    }

private:
    std::pair<uint8_t, uint8_t> last_{0, 0};
};

class FakeControl : public RadioControl {
public:
    LineState state;
    std::vector<std::string> log;  // "power=1", "reset=0", ...
    bool broken = false;
    bool setPower(bool on) override { return rec("power", on, state.power); }
    bool setAntenna(bool on) override { return rec("antenna", on, state.antenna); }
    bool setReset(bool a) override { return rec("reset", a, state.resetAsserted); }
    bool readState(LineState& out) override {
        out = state;
        return !broken;
    }
    std::string lastError() const override { return broken ? "no control" : ""; }

private:
    bool rec(const char* n, bool v, bool& field) {
        if (broken) return false;
        field = v;
        log.push_back(std::string(n) + "=" + (v ? "1" : "0"));
        return true;
    }
};

class FakeClock : public Clock {
public:
    std::vector<int> sleeps;
    void sleepMs(int ms) override { sleeps.push_back(ms); }
    int total() const {
        int t = 0;
        for (int s : sleeps) t += s;
        return t;
    }
};

// Synthetic patch bytes (not a real patch).
class MemoryPatches : public PatchProvider {
public:
    std::map<int, PatchSet> sets;
    std::vector<int> requested;
    bool load(int version, PatchSet& out, std::string& error) override {
        requested.push_back(version);
        auto it = sets.find(version);
        if (it == sets.end()) {
            error = "no patch for version " + std::to_string(version);
            return false;
        }
        out = it->second;
        return true;
    }
};

// Records every syscall the Linux transport makes.
class FakeSyscalls : public Syscalls {
public:
    struct Ioctl {
        unsigned long request;
        unsigned long arg;
    };
    std::vector<Ioctl> ioctls;
    std::vector<std::vector<uint8_t>> writes;
    std::string openedPath;
    unsigned long funcs = 0x1;
    bool openFails = false;
    int open(const char* path, int) override {
        openedPath = path;
        return openFails ? -1 : 7;
    }
    int close(int) override { return 0; }
    int ioctl(int, unsigned long req, unsigned long arg) override {
        ioctls.push_back({req, arg});
        if (req == 0x0705) *reinterpret_cast<unsigned long*>(arg) = funcs;
        return 0;
    }
    long write(int, const void* buf, size_t n) override {
        auto p = static_cast<const uint8_t*>(buf);
        writes.emplace_back(p, p + n);
        return static_cast<long>(n);
    }
    long read(int, void* buf, size_t n) override {
        std::fill_n(static_cast<uint8_t*>(buf), n, 0);
        return static_cast<long>(n);
    }
};

}  // namespace tef668x::test
