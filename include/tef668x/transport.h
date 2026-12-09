// SPDX-License-Identifier: Apache-2.0
// I2C transport to one TEF668x tuner at a fixed address.
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace tef668x {

// The only I2C address this library ever talks to. There is deliberately no API
// that takes an address: the bus also carries other chips (audio processor,
// charger) that this code must never reach.
inline constexpr uint16_t kTunerAddress = 0x64;

// Byte-level access to the tuner. A read is always a plain write of the command
// bytes followed by a plain read (STOP in between), never a combined transfer.
class Transport {
public:
    virtual ~Transport() = default;
    virtual bool write(const uint8_t* data, size_t len) = 0;
    virtual bool read(uint8_t* data, size_t len) = 0;
    virtual std::string lastError() const = 0;
};

// The system calls the Linux transport uses, so tests can check exactly which
// ioctls and transfers it makes.
class Syscalls {
public:
    virtual ~Syscalls() = default;
    virtual int open(const char* path, int flags) = 0;
    virtual int close(int fd) = 0;
    virtual int ioctl(int fd, unsigned long request, unsigned long arg) = 0;
    virtual long write(int fd, const void* buf, size_t len) = 0;
    virtual long read(int fd, void* buf, size_t len) = 0;
};

// Real libc calls. Available on Linux/Android; on other hosts every call fails.
Syscalls& realSyscalls();

// Linux i2c-dev transport. open() sets I2C_SLAVE to kTunerAddress exactly once
// and checks I2C_FUNCS for plain I2C. It never uses I2C_RDWR, I2C_SLAVE_FORCE or
// SMBus ioctls.
class LinuxI2cTransport : public Transport {
public:
    explicit LinuxI2cTransport(Syscalls& sys = realSyscalls());
    ~LinuxI2cTransport() override;
    LinuxI2cTransport(const LinuxI2cTransport&) = delete;
    LinuxI2cTransport& operator=(const LinuxI2cTransport&) = delete;

    bool open(const std::string& devicePath);
    void close();
    bool isOpen() const { return fd_ >= 0; }

    bool write(const uint8_t* data, size_t len) override;
    bool read(uint8_t* data, size_t len) override;
    std::string lastError() const override { return error_; }

    // ioctl numbers from <linux/i2c-dev.h>, kept here so the host tests can
    // build on macOS.
    static constexpr unsigned long kI2cSlave = 0x0703;
    static constexpr unsigned long kI2cFuncs = 0x0705;
    static constexpr unsigned long kFuncI2c = 0x00000001;

private:
    Syscalls& sys_;
    int fd_ = -1;
    std::string error_;
};

}  // namespace tef668x
