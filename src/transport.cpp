// SPDX-License-Identifier: Apache-2.0
#include "tef668x/transport.h"

#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <unistd.h>

#if defined(__linux__)
#include <sys/ioctl.h>
#endif

namespace tef668x {

namespace {

class LibcSyscalls : public Syscalls {
public:
    int open(const char* path, int flags) override { return ::open(path, flags); }
    int close(int fd) override { return ::close(fd); }
    int ioctl(int fd, unsigned long request, unsigned long arg) override {
#if defined(__linux__)
        return ::ioctl(fd, request, arg);
#else
        (void)fd;
        (void)request;
        (void)arg;
        errno = ENOTSUP;
        return -1;
#endif
    }
    long write(int fd, const void* buf, size_t len) override { return ::write(fd, buf, len); }
    long read(int fd, void* buf, size_t len) override { return ::read(fd, buf, len); }
};

}  // namespace

Syscalls& realSyscalls() {
    static LibcSyscalls s;
    return s;
}

LinuxI2cTransport::LinuxI2cTransport(Syscalls& sys) : sys_(sys) {}

LinuxI2cTransport::~LinuxI2cTransport() { close(); }

bool LinuxI2cTransport::open(const std::string& devicePath) {
    if (fd_ >= 0) {
        error_ = "already open";
        return false;
    }
    int fd = sys_.open(devicePath.c_str(), O_RDWR | O_CLOEXEC);
    if (fd < 0) {
        error_ = "open " + devicePath + ": " + std::strerror(errno);
        return false;
    }
    unsigned long funcs = 0;
    if (sys_.ioctl(fd, kI2cFuncs, reinterpret_cast<unsigned long>(&funcs)) < 0) {
        error_ = std::string("I2C_FUNCS: ") + std::strerror(errno);
        sys_.close(fd);
        return false;
    }
    if (!(funcs & kFuncI2c)) {
        error_ = "adapter has no plain I2C support";
        sys_.close(fd);
        return false;
    }
    if (sys_.ioctl(fd, kI2cSlave, kTunerAddress) < 0) {
        error_ = std::string("I2C_SLAVE: ") + std::strerror(errno);
        sys_.close(fd);
        return false;
    }
    fd_ = fd;
    error_.clear();
    return true;
}

void LinuxI2cTransport::close() {
    if (fd_ >= 0) {
        sys_.close(fd_);
        fd_ = -1;
    }
}

bool LinuxI2cTransport::write(const uint8_t* data, size_t len) {
    if (fd_ < 0) {
        error_ = "not open";
        return false;
    }
    long n = sys_.write(fd_, data, len);
    if (n != static_cast<long>(len)) {
        error_ = n < 0 ? std::string("write: ") + std::strerror(errno) : "short write";
        return false;
    }
    return true;
}

bool LinuxI2cTransport::read(uint8_t* data, size_t len) {
    if (fd_ < 0) {
        error_ = "not open";
        return false;
    }
    long n = sys_.read(fd_, data, len);
    if (n != static_cast<long>(len)) {
        error_ = n < 0 ? std::string("read: ") + std::strerror(errno) : "short read";
        return false;
    }
    return true;
}

}  // namespace tef668x
