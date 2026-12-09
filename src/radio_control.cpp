// SPDX-License-Identifier: Apache-2.0
#include "tef668x/radio_control.h"

#include <cerrno>
#include <chrono>
#include <cstring>
#include <fstream>
#include <thread>

namespace tef668x {

namespace {
class SteadyClock : public Clock {
public:
    void sleepMs(int ms) override {
        if (ms > 0) std::this_thread::sleep_for(std::chrono::milliseconds(ms));
    }
};
}  // namespace

Clock& realClock() {
    static SteadyClock c;
    return c;
}

bool SysfsRadioControl::writeAttr(const char* name, bool value, bool optional) {
    std::string path = dir_ + "/" + name;
    std::ofstream f(path);
    if (!f) {
        if (optional && errno == ENOENT) return true;
        error_ = "open " + path + ": " + std::strerror(errno);
        return false;
    }
    f << (value ? "1" : "0");
    f.flush();
    if (!f) {
        error_ = "write " + path + " failed";
        return false;
    }
    return true;
}

bool SysfsRadioControl::readAttr(const char* name, bool& value, bool optional, bool fallback) {
    std::string path = dir_ + "/" + name;
    std::ifstream f(path);
    if (!f) {
        if (optional && errno == ENOENT) {
            value = fallback;
            return true;
        }
        error_ = "open " + path + ": " + std::strerror(errno);
        return false;
    }
    std::string s;
    f >> s;
    if (s != "0" && s != "1") {
        error_ = path + ": unexpected value '" + s + "'";
        return false;
    }
    value = s == "1";
    return true;
}

bool SysfsRadioControl::setPower(bool on) { return writeAttr("power", on, false); }
bool SysfsRadioControl::setAntenna(bool on) { return writeAttr("antenna", on, true); }
bool SysfsRadioControl::setReset(bool asserted) { return writeAttr("reset", asserted, false); }

bool SysfsRadioControl::readState(LineState& out) {
    return readAttr("power", out.power, false, false) && readAttr("antenna", out.antenna, true, false) &&
           readAttr("reset", out.resetAsserted, false, true);
}

}  // namespace tef668x
