// SPDX-License-Identifier: Apache-2.0
// android.hardware.broadcastradio-service.tef668x
//
// Registers IBroadcastRadio/amfm without waiting for any device or file, so
// system_server's wait for the HAL returns at once. The chip is powered and
// patched on the first tune. Errors are reported to clients, never by exiting.
#include <android-base/logging.h>
#include <android-base/properties.h>
#include <android/binder_manager.h>
#include <android/binder_process.h>

#include <chrono>
#include <memory>

#include "BroadcastRadio.h"
#include "tef668x/elf_patch.h"
#include "tef668x/file_patch.h"
#include "tef668x/radio_control.h"
#include "tef668x/radio_core.h"
#include "tef668x/transport.h"
#include "tef668x/tuner.h"

using aidl::android::hardware::broadcastradio::BroadcastRadio;

namespace {

constexpr const char* kI2cDevice = "/dev/i2c-4";
constexpr const char* kControlDir = "/sys/devices/platform/fyt-ioctrl/radio";
constexpr const char* kStockModule = "/mnt/vendor/socko/nxp685x_fm.ko";
// Optional: a directory with <version>.patch and <version>.lut the user supplies.
constexpr const char* kPatchDirProperty = "ro.vendor.tef668x.patch_dir";

int64_t monotonicMs() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

}  // namespace

int main() {
    android::base::SetDefaultTag("tef668x-hal");
    ABinderProcess_setThreadPoolMaxThreadCount(2);
    ABinderProcess_startThreadPool();

    tef668x::LinuxI2cTransport transport;
    tef668x::SysfsRadioControl control(kControlDir);
    std::unique_ptr<tef668x::PatchProvider> patches;
    const std::string patchDir = android::base::GetProperty(kPatchDirProperty, "");
    if (!patchDir.empty())
        patches = std::make_unique<tef668x::DirectoryPatchProvider>(patchDir);
    else
        patches = std::make_unique<tef668x::ModulePatchProvider>(kStockModule);

    tef668x::Tuner tuner(transport, control, *patches);
    // The listener is the service object, created next; RadioCore only stores
    // the reference, so a forwarding listener breaks the construction cycle.
    struct Forward : tef668x::RadioListener {
        tef668x::RadioListener* to = nullptr;
        void onTuneFailed(tef668x::HalResult r, uint32_t khz) override { to->onTuneFailed(r, khz); }
        void onProgramChanged(const tef668x::ProgramState& s) override { to->onProgramChanged(s); }
        void onParametersUpdated(const std::vector<tef668x::KeyValue>& p) override { to->onParametersUpdated(p); }
    } forward;
    tef668x::RadioCore core(tuner, forward, monotonicMs);
    auto service = ndk::SharedRefBase::make<BroadcastRadio>(core);
    forward.to = service->listener();

    // Open the bus on the worker thread, which owns all device access. It is
    // queued before registration, so it runs before any client request; it is
    // only I2C_FUNCS and one I2C_SLAVE(0x64), no bus traffic, and does not
    // delay registration. If it fails, the first tune reports no_chip and the
    // service stays up.
    service->postStartup([&transport] {
        if (!transport.open(kI2cDevice))
            LOG(ERROR) << "cannot open " << kI2cDevice << ": " << transport.lastError();
    });

    const std::string instance = std::string(BroadcastRadio::descriptor) + "/amfm";
    binder_status_t st = AServiceManager_addService(service->asBinder().get(), instance.c_str());
    CHECK_EQ(st, STATUS_OK) << "cannot register " << instance;

    ABinderProcess_joinThreadPool();
    return EXIT_FAILURE;  // not reached
}
