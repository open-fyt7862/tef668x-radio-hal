// SPDX-License-Identifier: Apache-2.0
// AIDL android.hardware.broadcastradio adapter around tef668x::RadioCore.
//
// Built only inside an AOSP tree (see android/README.md). All behaviour lives
// in RadioCore, which the host tests cover; this file only converts types and
// runs RadioCore on one worker thread.
#pragma once

#include <aidl/android/hardware/broadcastradio/BnBroadcastRadio.h>

#include <condition_variable>
#include <deque>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <thread>

#include "tef668x/radio_core.h"

namespace aidl::android::hardware::broadcastradio {

class BroadcastRadio : public BnBroadcastRadio, private ::tef668x::RadioListener {
public:
    // `core` must outlive this object. The worker thread starts here.
    explicit BroadcastRadio(::tef668x::RadioCore& core);
    ~BroadcastRadio() override;

    // The object RadioCore reports to (this service).
    ::tef668x::RadioListener* listener() { return this; }
    // Runs `fn` on the worker thread before any request queued after it.
    void postStartup(std::function<void()> fn) { post({std::move(fn), {}}); }

    ndk::ScopedAStatus getAmFmRegionConfig(bool full, AmFmRegionConfig* returnConfigs) override;
    ndk::ScopedAStatus getDabRegionConfig(std::vector<DabTableEntry>* returnConfigs) override;
    ndk::ScopedAStatus getImage(int32_t id, std::vector<uint8_t>* returnImage) override;
    ndk::ScopedAStatus getProperties(Properties* returnProperties) override;
    ndk::ScopedAStatus setTunerCallback(const std::shared_ptr<ITunerCallback>& callback) override;
    ndk::ScopedAStatus unsetTunerCallback() override;
    ndk::ScopedAStatus tune(const ProgramSelector& program) override;
    ndk::ScopedAStatus seek(bool directionUp, bool skipSubChannel) override;
    ndk::ScopedAStatus step(bool directionUp) override;
    ndk::ScopedAStatus cancel() override;
    ndk::ScopedAStatus startProgramListUpdates(const ProgramFilter& filter) override;
    ndk::ScopedAStatus stopProgramListUpdates() override;
    ndk::ScopedAStatus isConfigFlagSet(ConfigFlag flag, bool* returnIsSet) override;
    ndk::ScopedAStatus setConfigFlag(ConfigFlag flag, bool in_value) override;
    ndk::ScopedAStatus setParameters(const std::vector<VendorKeyValue>& parameters,
                                     std::vector<VendorKeyValue>* returnParameters) override;
    ndk::ScopedAStatus getParameters(const std::vector<std::string>& keys,
                                     std::vector<VendorKeyValue>* returnParameters) override;
    ndk::ScopedAStatus registerAnnouncementListener(
            const std::shared_ptr<IAnnouncementListener>& listener,
            const std::vector<AnnouncementType>& enabled,
            std::shared_ptr<ICloseHandle>* returnCloseHandle) override;

private:
    struct Job {
        std::function<void()> run;
        std::function<void()> cancelled;  // may be empty
    };

    // RadioListener, called on the worker thread.
    void onTuneFailed(::tef668x::HalResult result, uint32_t freqKhz) override;
    void onProgramChanged(const ::tef668x::ProgramState& state) override;
    void onParametersUpdated(const std::vector<::tef668x::KeyValue>& params) override;

    std::shared_ptr<ITunerCallback> callback();
    void post(Job job);
    // Runs `fn` on the worker thread and waits for it.
    template <typename T>
    T runSync(std::function<T()> fn);
    void workerLoop();

    ::tef668x::RadioCore& core_;

    std::mutex callbackMutex_;
    std::shared_ptr<ITunerCallback> callback_;

    std::mutex queueMutex_;
    std::condition_variable queueCv_;
    std::deque<Job> queue_;
    bool stopping_ = false;
    std::thread worker_;
};

}  // namespace aidl::android::hardware::broadcastradio
