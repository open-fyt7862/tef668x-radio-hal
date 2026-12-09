// SPDX-License-Identifier: Apache-2.0
// Tuner power, reset and antenna lines, owned by the board-control driver.
// This library only asks for logical states; it never drives GPIOs itself.
#pragma once

#include <string>

namespace tef668x {

struct LineState {
    bool power = false;
    bool antenna = false;
    bool resetAsserted = true;
};

class RadioControl {
public:
    virtual ~RadioControl() = default;
    virtual bool setPower(bool on) = 0;
    virtual bool setAntenna(bool on) = 0;
    virtual bool setReset(bool asserted) = 0;
    virtual bool readState(LineState& out) = 0;
    virtual std::string lastError() const = 0;
};

// Backend for a directory holding `power`, `antenna` and `reset` attribute
// files that accept and report "0" or "1" (for Stage 3:
// /sys/devices/platform/fyt-ioctrl/radio). A missing `antenna` file is treated
// as a board without an antenna line: writes succeed and do nothing.
class SysfsRadioControl : public RadioControl {
public:
    explicit SysfsRadioControl(std::string dir) : dir_(std::move(dir)) {}
    bool setPower(bool on) override;
    bool setAntenna(bool on) override;
    bool setReset(bool asserted) override;
    bool readState(LineState& out) override;
    std::string lastError() const override { return error_; }

private:
    bool writeAttr(const char* name, bool value, bool optional);
    bool readAttr(const char* name, bool& value, bool optional, bool fallback);
    std::string dir_;
    std::string error_;
};

// Time source, so tests do not really wait.
class Clock {
public:
    virtual ~Clock() = default;
    virtual void sleepMs(int ms) = 0;
};

Clock& realClock();

}  // namespace tef668x
