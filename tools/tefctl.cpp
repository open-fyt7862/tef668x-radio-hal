// SPDX-License-Identifier: Apache-2.0
// tefctl: bench tool for one TEF668x tuner at 0x64. See cli.cpp for usage.
#include <chrono>
#include <cstdio>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "cli.h"
#include "tef668x/elf_patch.h"
#include "tef668x/file_patch.h"
#include "tef668x/rds.h"
#include "tef668x/transport.h"
#include "tef668x/tuner.h"

using namespace tef668x;
using Clk = std::chrono::steady_clock;

namespace {

// Used with --control none: another driver already holds the lines.
class NoControl : public RadioControl {
public:
    bool setPower(bool) override { return true; }
    bool setAntenna(bool) override { return true; }
    bool setReset(bool) override { return true; }
    bool readState(LineState&) override { return false; }
    std::string lastError() const override { return "line control disabled (--control none)"; }
};

class NoPatch : public PatchProvider {
public:
    bool load(int version, PatchSet&, std::string& error) override {
        error = "no --patch-dir or --patch-module given (needed for version " + std::to_string(version) + ")";
        return false;
    }
};

std::string freqText(Band b, uint16_t f) {
    char buf[32];
    if (b == Band::kFm)
        std::snprintf(buf, sizeof buf, "FM %u.%02u MHz", f / 100, f % 100);
    else
        std::snprintf(buf, sizeof buf, "AM %u kHz", f);
    return buf;
}

void printRds(const RdsState& s) {
    char pi[8] = "-";
    if (s.pi) std::snprintf(pi, sizeof pi, "%04X", *s.pi);
    std::printf("  rds pi=%s pty=%u tp=%d ta=%d ps='%s' rt='%s' af=%zu", pi, s.pty, s.tp, s.ta, s.ps.c_str(),
                s.radioText.c_str(), s.afKhz.size());
    if (s.clock)
        std::printf(" ct=%04d-%02d-%02d %02d:%02d UTC%+.1fh", s.clock->year, s.clock->month, s.clock->day,
                    s.clock->hour, s.clock->minute, s.clock->offsetHalfHours / 2.0);
    if (!s.rtPlusTitle.empty() || !s.rtPlusArtist.empty())
        std::printf(" title='%s' artist='%s'", s.rtPlusTitle.c_str(), s.rtPlusArtist.c_str());
    std::printf("\n");
}

int run(cli::Parsed& p) {
    LinuxI2cTransport transport;
    if (!transport.open(p.options.device)) {
        std::fprintf(stderr, "tefctl: %s\n", transport.lastError().c_str());
        return 2;
    }
    std::unique_ptr<RadioControl> control;
    if (p.options.control == "none")
        control = std::make_unique<NoControl>();
    else
        control = std::make_unique<SysfsRadioControl>(p.options.control);
    std::unique_ptr<PatchProvider> patches;
    if (!p.options.patchModule.empty())
        patches = std::make_unique<ModulePatchProvider>(p.options.patchModule);
    else if (!p.options.patchDir.empty())
        patches = std::make_unique<DirectoryPatchProvider>(p.options.patchDir);
    else
        patches = std::make_unique<NoPatch>();

    Tuner tuner(transport, *control, *patches);
    tuner.setTimings(p.options.timings);
    tuner.setRegion(cli::regionFor(p.options.region));
    tuner.setReferenceClock({p.options.clockHz, 0});

    for (const auto& c : p.commands) {
        const auto t0 = Clk::now();
        Status s = Status::kOk;
        std::string detail;
        const char* name = "";
        switch (c.op) {
            case cli::Op::kId: {
                name = "id";
                Identification id;
                s = tuner.identify(id);
                char buf[96];
                std::snprintf(buf, sizeof buf, "device=0x%04X hw=0x%04X sw=0x%04X patch_version=%d", id.device,
                              id.hwVersion, id.swVersion, chipPatchVersion(id.hwVersion, id.swVersion));
                detail = buf;
                break;
            }
            case cli::Op::kStatus: {
                name = "status";
                uint16_t op = 0;
                s = tuner.operationStatus(op);
                detail = "operation_status=" + std::to_string(op);
                LineState ls;
                if (control->readState(ls))
                    detail += " power=" + std::to_string(ls.power) + " antenna=" + std::to_string(ls.antenna) +
                              " reset=" + std::to_string(ls.resetAsserted);
                break;
            }
            case cli::Op::kUp:
                name = "up";
                s = tuner.powerUp();
                detail = "patch_version=" + std::to_string(tuner.patchVersion());
                break;
            case cli::Op::kAttach:
                name = "attach";
                s = tuner.attach();
                break;
            case cli::Op::kDown:
                name = "down";
                s = tuner.powerDown();
                break;
            case cli::Op::kRecover:
                name = "recover";
                s = tuner.recover();
                break;
            case cli::Op::kTune:
                name = "tune";
                s = tuner.tune(c.band, c.freq);
                detail = freqText(c.band, c.freq);
                break;
            case cli::Op::kSeek: {
                name = "seek";
                uint16_t f = 0;
                s = tuner.seek(c.flag, {}, &f);
                detail = freqText(tuner.band(), f);
                break;
            }
            case cli::Op::kStep:
                name = "step";
                s = tuner.step(c.flag);
                detail = freqText(tuner.band(), tuner.frequency());
                break;
            case cli::Op::kQuality: {
                name = "quality";
                Quality q;
                s = tuner.quality(q);
                char buf[160];
                std::snprintf(buf, sizeof buf,
                              "status=0x%04X level=%.1fdBuV usn=%.1f%% wam=%.1f%% offset=%.1fkHz bw=%.1fkHz mod=%.1f%%",
                              q.status, q.levelTenthDbuv / 10.0, q.usnTenthPct / 10.0, q.wamTenthPct / 10.0,
                              q.offsetTenthKhz / 10.0, q.bandwidthTenthKhz / 10.0, q.modulationTenthPct / 10.0);
                detail = buf;
                break;
            }
            case cli::Op::kRds: {
                name = "rds";
                RdsDecoder dec;
                int groups = 0, polls = 0;
                const auto end = Clk::now() + std::chrono::seconds(c.value);
                while (s == Status::kOk && Clk::now() < end) {
                    RdsBlocks b;
                    bool ready = false;
                    s = tuner.readRds(b, ready);
                    ++polls;
                    if (s == Status::kOk && ready) {
                        ++groups;
                        if (dec.feed(b.block, b.error)) printRds(dec.state());
                    } else {
                        std::this_thread::sleep_for(std::chrono::milliseconds(20));
                    }
                }
                detail = "groups=" + std::to_string(groups) + " polls=" + std::to_string(polls);
                break;
            }
            case cli::Op::kWait:
                name = "wait";
                std::this_thread::sleep_for(std::chrono::seconds(c.value));
                break;
            case cli::Op::kMute:
                name = "mute";
                s = tuner.setMute(c.flag);
                break;
            case cli::Op::kVolume:
                name = "volume";
                s = tuner.setVolume(static_cast<int16_t>(c.value));
                break;
        }
        const long ms = static_cast<long>(
            std::chrono::duration_cast<std::chrono::milliseconds>(Clk::now() - t0).count());
        if (s != Status::kOk) {
            std::printf("%s: FAIL %s (%s) after %ld ms\n", name, statusName(s), tuner.lastError().c_str(), ms);
            return 1;
        }
        std::printf("%s: ok %s(%ld ms)\n", name, detail.empty() ? "" : (detail + " ").c_str(), ms);
    }
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    std::vector<std::string> args(argv + 1, argv + argc);
    cli::Parsed p;
    std::string error;
    if (!cli::parse(args, p, error)) {
        std::fprintf(stderr, "tefctl: %s\n\n%s", error.c_str(), cli::usage());
        return 2;
    }
    if (p.help) {
        std::printf("%s", cli::usage());
        return 0;
    }
    return run(p);
}
