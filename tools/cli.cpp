// SPDX-License-Identifier: Apache-2.0
#include "cli.h"

#include <cerrno>
#include <cstdlib>
#include <map>

namespace tef668x::cli {

namespace {

bool parseInt(const std::string& s, long lo, long hi, long& out) {
    if (s.empty()) return false;
    char* end = nullptr;
    errno = 0;
    long v = std::strtol(s.c_str(), &end, 10);
    if (errno != 0 || *end != '\0' || v < lo || v > hi) return false;
    out = v;
    return true;
}

// Parses a non-negative decimal with at most `decimals` fraction digits, scaled
// by 10^decimals. "98.1" with 2 gives 9810.
bool parseFixed(const std::string& s, int decimals, long hi, long& out) {
    if (s.empty()) return false;
    long whole = 0, frac = 0;
    int fracDigits = 0;
    bool dot = false, any = false;
    for (char c : s) {
        if (c == '.') {
            if (dot) return false;
            dot = true;
            continue;
        }
        if (c < '0' || c > '9') return false;
        any = true;
        if (dot) {
            if (++fracDigits > decimals) return false;
            frac = frac * 10 + (c - '0');
        } else {
            whole = whole * 10 + (c - '0');
            if (whole > hi) return false;
        }
    }
    if (!any) return false;
    for (int i = fracDigits; i < decimals; ++i) frac *= 10;
    long scale = 1;
    for (int i = 0; i < decimals; ++i) scale *= 10;
    out = whole * scale + frac;
    return out <= hi;
}

int* timingField(PowerTimings& t, const std::string& name) {
    static const std::map<std::string, int PowerTimings::*> fields = {
        {"off_settle", &PowerTimings::offSettle},       {"power_settle", &PowerTimings::powerSettle},
        {"reset_hold", &PowerTimings::resetHold},       {"reset_release", &PowerTimings::resetRelease},
        {"recover_off", &PowerTimings::recoverOff},     {"recover_on", &PowerTimings::recoverOn},
        {"firmware_start", &PowerTimings::firmwareStart}, {"activate", &PowerTimings::activate},
    };
    auto it = fields.find(name);
    return it == fields.end() ? nullptr : &(t.*(it->second));
}

}  // namespace

bool parseFrequency(const std::string& in, Band& band, uint16_t& freq, std::string& error) {
    std::string s = in;
    int forced = 0;  // 1 fm, 2 am
    if (s.rfind("fm:", 0) == 0) {
        forced = 1;
        s = s.substr(3);
    } else if (s.rfind("am:", 0) == 0) {
        forced = 2;
        s = s.substr(3);
    }
    const bool hasDot = s.find('.') != std::string::npos;
    const bool fm = forced == 1 || (forced == 0 && hasDot);
    long v = 0;
    if (fm) {
        if (!parseFixed(s, 2, 65535, v) || v < 6400 || v > 10800) {
            error = "bad FM frequency '" + in + "' (MHz, 64.00-108.00)";
            return false;
        }
        band = Band::kFm;
    } else {
        if (!parseInt(s, 144, 30000, v)) {
            error = "bad AM frequency '" + in + "' (kHz, 144-30000)";
            return false;
        }
        band = Band::kAm;
    }
    freq = static_cast<uint16_t>(v);
    return true;
}

RegionConfig regionFor(const std::string& name) {
    RegionConfig r;
    if (name == "us") {
        r.fmMin = 8790;
        r.fmMax = 10790;
        r.fmStep = 20;
        r.amMin = 530;
        r.amMax = 1710;
        r.amStep = 10;
        r.deemphasisUs = 75;
        r.rbds = true;
    }
    return r;
}

bool parse(const std::vector<std::string>& args, Parsed& out, std::string& error) {
    out = Parsed{};
    size_t i = 0;
    auto need = [&](const std::string& what, std::string& v) {
        if (i + 1 >= args.size()) {
            error = what + " needs a value";
            return false;
        }
        v = args[++i];
        return true;
    };
    for (; i < args.size(); ++i) {
        const std::string& a = args[i];
        std::string v;
        if (a == "-h" || a == "--help") {
            out.help = true;
            return true;
        } else if (a == "--dev") {
            if (!need(a, out.options.device)) return false;
        } else if (a == "--control") {
            if (!need(a, out.options.control)) return false;
        } else if (a == "--patch-dir") {
            if (!need(a, out.options.patchDir)) return false;
        } else if (a == "--patch-module") {
            if (!need(a, out.options.patchModule)) return false;
        } else if (a == "--region") {
            if (!need(a, v)) return false;
            if (v != "eu" && v != "us") {
                error = "--region must be eu or us";
                return false;
            }
            out.options.region = v;
        } else if (a == "--clock") {
            long hz = 0;
            if (!need(a, v)) return false;
            if (!parseInt(v, 1000000, 60000000, hz)) {
                error = "--clock must be 1000000-60000000 Hz";
                return false;
            }
            out.options.clockHz = static_cast<uint32_t>(hz);
        } else if (a == "--timing") {
            if (!need(a, v)) return false;
            auto eq = v.find('=');
            long ms = 0;
            int* f = eq == std::string::npos ? nullptr : timingField(out.options.timings, v.substr(0, eq));
            if (!f || !parseInt(v.substr(eq + 1), 0, 10000, ms)) {
                error = "bad --timing '" + v + "' (name=ms, 0-10000)";
                return false;
            }
            *f = static_cast<int>(ms);
        } else if (a.rfind("--", 0) == 0) {
            error = "unknown option " + a;
            return false;
        } else {
            break;  // commands start here
        }
    }
    if (!out.options.patchDir.empty() && !out.options.patchModule.empty()) {
        error = "--patch-dir and --patch-module exclude each other";
        return false;
    }

    for (; i < args.size(); ++i) {
        const std::string& a = args[i];
        Command c{Op::kId};
        std::string v;
        auto upDown = [&](Op op) {
            if (!need(a, v)) return false;
            if (v != "up" && v != "down") {
                error = a + " takes up or down";
                return false;
            }
            c.op = op;
            c.flag = v == "up";
            return true;
        };
        auto seconds = [&](Op op) {
            long s = 0;
            if (!need(a, v)) return false;
            if (!parseInt(v, 1, 3600, s)) {
                error = a + " takes 1-3600 seconds";
                return false;
            }
            c.op = op;
            c.value = static_cast<int>(s);
            return true;
        };
        if (a == "id") {
            c.op = Op::kId;
        } else if (a == "status") {
            c.op = Op::kStatus;
        } else if (a == "up") {
            c.op = Op::kUp;
        } else if (a == "attach") {
            c.op = Op::kAttach;
        } else if (a == "down") {
            c.op = Op::kDown;
        } else if (a == "recover") {
            c.op = Op::kRecover;
        } else if (a == "quality") {
            c.op = Op::kQuality;
        } else if (a == "tune") {
            if (!need(a, v) || !parseFrequency(v, c.band, c.freq, error)) {
                if (error.empty()) error = "tune needs a frequency";
                return false;
            }
            c.op = Op::kTune;
        } else if (a == "seek") {
            if (!upDown(Op::kSeek)) return false;
        } else if (a == "step") {
            if (!upDown(Op::kStep)) return false;
        } else if (a == "rds") {
            if (!seconds(Op::kRds)) return false;
        } else if (a == "wait") {
            if (!seconds(Op::kWait)) return false;
        } else if (a == "mute") {
            if (!need(a, v)) return false;
            if (v != "on" && v != "off") {
                error = "mute takes on or off";
                return false;
            }
            c.op = Op::kMute;
            c.flag = v == "on";
        } else if (a == "volume") {
            long tenth = 0;
            bool neg = false;
            if (!need(a, v)) return false;
            std::string num = v;
            if (!num.empty() && num[0] == '-') {
                neg = true;
                num = num.substr(1);
            }
            if (!parseFixed(num, 1, 599, tenth) || (neg ? tenth > 599 : tenth > 240)) {
                error = "volume takes dB, -59.9 to 24.0";
                return false;
            }
            c.op = Op::kVolume;
            c.value = static_cast<int>(neg ? -tenth : tenth);
        } else {
            error = "unknown command " + a;
            return false;
        }
        out.commands.push_back(c);
    }
    if (out.commands.empty()) {
        error = "no command given";
        return false;
    }
    return true;
}

const char* usage() {
    return "usage: tefctl [options] command [command ...]\n"
           "Runs the commands in order in one process and stops at the first failure.\n"
           "\n"
           "options:\n"
           "  --dev PATH         i2c-dev node (default /dev/i2c-4); the address is always 0x64\n"
           "  --control DIR|none tuner line files power/antenna/reset\n"
           "                     (default /sys/devices/platform/fyt-ioctrl/radio);\n"
           "                     none: another driver holds the lines, line commands are skipped\n"
           "  --patch-dir DIR    holds <version>.patch and optional <version>.lut (user-supplied)\n"
           "  --patch-module KO  read the patch from the stock tuner module file (read-only,\n"
           "                     never loaded), e.g. /mnt/vendor/socko/nxp685x_fm.ko\n"
           "  --region eu|us     band limits and de-emphasis (default eu)\n"
           "  --clock HZ         reference clock (default 4000000)\n"
           "  --timing NAME=MS   off_settle power_settle reset_hold reset_release\n"
           "                     recover_off recover_on firmware_start activate\n"
           "\n"
           "commands:\n"
           "  id | status | up | attach | down | recover | quality\n"
           "  tune FREQ         98.1 or fm:98.1 (MHz), 1000 or am:1000 (kHz)\n"
           "  seek up|down | step up|down\n"
           "  rds SECONDS       decode RDS and print changes\n"
           "  wait SECONDS      stay tuned (listen)\n"
           "  mute on|off | volume DB\n"
           "\n"
           "example: tefctl --patch-dir /sdcard/tef up tune 98.1 quality rds 20 down\n";
}

}  // namespace tef668x::cli
