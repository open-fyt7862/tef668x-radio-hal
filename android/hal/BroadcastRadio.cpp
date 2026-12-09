// SPDX-License-Identifier: Apache-2.0
#include "BroadcastRadio.h"

#include <android-base/logging.h>

#include <chrono>

namespace aidl::android::hardware::broadcastradio {

using ::ndk::ScopedAStatus;

namespace {

constexpr auto kPollInterval = std::chrono::milliseconds(100);

ScopedAStatus error(Result r, const char* msg) {
    return ScopedAStatus::fromServiceSpecificErrorWithMessage(static_cast<int32_t>(r), msg);
}

ScopedAStatus fromCore(::tef668x::HalResult r, const char* msg) {
    if (r == ::tef668x::HalResult::kOk) return ScopedAStatus::ok();
    return error(static_cast<Result>(static_cast<int32_t>(r)), msg);
}

ProgramIdentifier identifier(IdentifierType type, int64_t value) {
    ProgramIdentifier id;
    id.type = type;
    id.value = value;
    return id;
}

ProgramSelector selectorKhz(uint32_t khz) {
    ProgramSelector sel;
    sel.primaryId = identifier(IdentifierType::AMFM_FREQUENCY_KHZ, khz);
    return sel;
}

// The frequency of an AM/FM selector: the primary identifier or a secondary one.
bool frequencyOf(const ProgramSelector& sel, uint32_t* khz) {
    if (sel.primaryId.type == IdentifierType::AMFM_FREQUENCY_KHZ) {
        *khz = static_cast<uint32_t>(sel.primaryId.value);
        return true;
    }
    for (const auto& id : sel.secondaryIds) {
        if (id.type == IdentifierType::AMFM_FREQUENCY_KHZ) {
            *khz = static_cast<uint32_t>(id.value);
            return true;
        }
    }
    return false;
}

ProgramInfo toProgramInfo(const ::tef668x::ProgramState& s) {
    ProgramInfo info;
    info.selector = selectorKhz(s.freqKhz);
    if (s.pi) info.selector.secondaryIds.push_back(identifier(IdentifierType::RDS_PI, *s.pi));
    info.logicallyTunedTo = identifier(IdentifierType::AMFM_FREQUENCY_KHZ, s.freqKhz);
    info.physicallyTunedTo = info.logicallyTunedTo;
    info.infoFlags = ProgramInfo::FLAG_LIVE | ProgramInfo::FLAG_SIGNAL_ACQUISITION;
    if (s.tunable) info.infoFlags |= ProgramInfo::FLAG_TUNABLE;
    if (s.tp) info.infoFlags |= ProgramInfo::FLAG_TRAFFIC_PROGRAM;
    if (s.ta) info.infoFlags |= ProgramInfo::FLAG_TRAFFIC_ANNOUNCEMENT;
    info.signalQuality = s.signalQuality;
    if (!s.ps.empty()) info.metadata.push_back(Metadata::make<Metadata::Tag::rdsPs>(s.ps));
    if (!s.radioText.empty()) info.metadata.push_back(Metadata::make<Metadata::Tag::rdsRt>(s.radioText));
    if (!s.title.empty()) info.metadata.push_back(Metadata::make<Metadata::Tag::songTitle>(s.title));
    if (!s.artist.empty()) info.metadata.push_back(Metadata::make<Metadata::Tag::songArtist>(s.artist));
    if (!s.album.empty()) info.metadata.push_back(Metadata::make<Metadata::Tag::songAlbum>(s.album));
    if (s.pi) {
        if (s.rbds)
            info.metadata.push_back(Metadata::make<Metadata::Tag::rbdsPty>(static_cast<int32_t>(s.pty)));
        else
            info.metadata.push_back(Metadata::make<Metadata::Tag::rdsPty>(static_cast<int32_t>(s.pty)));
    }
    if (!s.rdsClock.empty()) {
        VendorKeyValue kv;
        kv.key = "tef668x.rds.ct";
        kv.value = s.rdsClock;
        info.vendorInfo.push_back(kv);
    }
    return info;
}

std::vector<VendorKeyValue> toAidl(const std::vector<::tef668x::KeyValue>& in) {
    std::vector<VendorKeyValue> out;
    for (const auto& kv : in) {
        VendorKeyValue v;
        v.key = kv.key;
        v.value = kv.value;
        out.push_back(v);
    }
    return out;
}

}  // namespace

BroadcastRadio::BroadcastRadio(::tef668x::RadioCore& core) : core_(core) {
    worker_ = std::thread([this] { workerLoop(); });
}

BroadcastRadio::~BroadcastRadio() {
    {
        std::lock_guard<std::mutex> lk(queueMutex_);
        stopping_ = true;
    }
    queueCv_.notify_all();
    worker_.join();
}

void BroadcastRadio::workerLoop() {
    std::unique_lock<std::mutex> lk(queueMutex_);
    while (!stopping_) {
        if (queue_.empty()) {
            queueCv_.wait_for(lk, kPollInterval, [this] { return stopping_ || !queue_.empty(); });
            if (stopping_) break;
            if (queue_.empty()) {
                lk.unlock();
                core_.poll();
                lk.lock();
                continue;
            }
        }
        Job job = std::move(queue_.front());
        queue_.pop_front();
        lk.unlock();
        job.run();
        lk.lock();
    }
}

void BroadcastRadio::post(Job job) {
    {
        std::lock_guard<std::mutex> lk(queueMutex_);
        queue_.push_back(std::move(job));
    }
    queueCv_.notify_one();
}

template <typename T>
T BroadcastRadio::runSync(std::function<T()> fn) {
    auto task = std::make_shared<std::packaged_task<T()>>(std::move(fn));
    std::future<T> result = task->get_future();
    post({[task] { (*task)(); }, {}});
    return result.get();
}

std::shared_ptr<ITunerCallback> BroadcastRadio::callback() {
    std::lock_guard<std::mutex> lk(callbackMutex_);
    return callback_;
}

void BroadcastRadio::onTuneFailed(::tef668x::HalResult result, uint32_t freqKhz) {
    auto cb = callback();
    if (!cb) return;
    cb->onTuneFailed(static_cast<Result>(static_cast<int32_t>(result)),
                     freqKhz ? selectorKhz(freqKhz) : ProgramSelector{});
}

void BroadcastRadio::onProgramChanged(const ::tef668x::ProgramState& state) {
    auto cb = callback();
    if (cb) cb->onCurrentProgramInfoChanged(toProgramInfo(state));
}

void BroadcastRadio::onParametersUpdated(const std::vector<::tef668x::KeyValue>& params) {
    auto cb = callback();
    if (cb) cb->onParametersUpdated(toAidl(params));
}

ScopedAStatus BroadcastRadio::getProperties(Properties* out) {
    out->maker = "tef668x-radio-hal";
    out->product = "NXP TEF668x AM/FM tuner";
    out->version = "1";
    out->serial = "";
    out->supportedIdentifierTypes = {IdentifierType::AMFM_FREQUENCY_KHZ, IdentifierType::RDS_PI};
    out->vendorInfo = {};
    return ScopedAStatus::ok();
}

ScopedAStatus BroadcastRadio::getAmFmRegionConfig(bool /*full*/, AmFmRegionConfig* out) {
    // `full` asks for every range the hardware can tune; we report the current
    // region in both cases, which the interface allows for a fixed-region HAL.
    *out = runSync<AmFmRegionConfig>([this] {
        AmFmRegionConfig c;
        for (const auto& r : core_.bandRanges()) {
            AmFmBandRange range;
            range.lowerBound = static_cast<int32_t>(r.lowerKhz);
            range.upperBound = static_cast<int32_t>(r.upperKhz);
            range.spacing = static_cast<int32_t>(r.spacingKhz);
            range.seekSpacing = static_cast<int32_t>(r.seekSpacingKhz);
            c.ranges.push_back(range);
        }
        c.fmDeemphasis = core_.deemphasisFlags();
        c.fmRds = core_.rdsFlags();
        return c;
    });
    return ScopedAStatus::ok();
}

ScopedAStatus BroadcastRadio::getDabRegionConfig(std::vector<DabTableEntry>* out) {
    out->clear();
    return ScopedAStatus::ok();
}

ScopedAStatus BroadcastRadio::getImage(int32_t /*id*/, std::vector<uint8_t>* out) {
    out->clear();
    return ScopedAStatus::ok();
}

ScopedAStatus BroadcastRadio::setTunerCallback(const std::shared_ptr<ITunerCallback>& cb) {
    if (cb == nullptr) return error(Result::INVALID_ARGUMENTS, "cannot set tuner callback to null");
    std::lock_guard<std::mutex> lk(callbackMutex_);
    callback_ = cb;
    return ScopedAStatus::ok();
}

ScopedAStatus BroadcastRadio::unsetTunerCallback() {
    {
        std::lock_guard<std::mutex> lk(callbackMutex_);
        callback_ = nullptr;
    }
    post({[this] { core_.release(); }, {}});
    return ScopedAStatus::ok();
}

ScopedAStatus BroadcastRadio::tune(const ProgramSelector& program) {
    if (!callback()) return error(Result::INVALID_STATE, "callback is not registered");
    uint32_t khz = 0;
    if (!frequencyOf(program, &khz)) return error(Result::NOT_SUPPORTED, "selector has no AM/FM frequency");
    ::tef668x::HalResult check = runSync<::tef668x::HalResult>([this, khz] { return core_.checkTune(khz); });
    if (check != ::tef668x::HalResult::kOk) return fromCore(check, "frequency not tunable in this region");
    post({[this, khz] { core_.tune(khz); },
          [this, khz] { onTuneFailed(::tef668x::HalResult::kCanceled, khz); }});
    return ScopedAStatus::ok();
}

ScopedAStatus BroadcastRadio::seek(bool directionUp, bool /*skipSubChannel*/) {
    if (!callback()) return error(Result::INVALID_STATE, "callback is not registered");
    post({[this, directionUp] { core_.seek(directionUp); },
          [this] { onTuneFailed(::tef668x::HalResult::kCanceled, 0); }});
    return ScopedAStatus::ok();
}

ScopedAStatus BroadcastRadio::step(bool directionUp) {
    if (!callback()) return error(Result::INVALID_STATE, "callback is not registered");
    post({[this, directionUp] { core_.step(directionUp); },
          [this] { onTuneFailed(::tef668x::HalResult::kCanceled, 0); }});
    return ScopedAStatus::ok();
}

ScopedAStatus BroadcastRadio::cancel() {
    // Drops queued tune, seek and step requests. A request already running on
    // the chip (a seek in progress) finishes; the chip cannot stop mid-step.
    std::deque<Job> dropped;
    {
        std::lock_guard<std::mutex> lk(queueMutex_);
        std::deque<Job> keep;
        for (auto& j : queue_) (j.cancelled ? dropped : keep).push_back(std::move(j));
        queue_.swap(keep);
    }
    for (auto& j : dropped) j.cancelled();
    return ScopedAStatus::ok();
}

ScopedAStatus BroadcastRadio::startProgramListUpdates(const ProgramFilter& /*filter*/) {
    return error(Result::NOT_SUPPORTED, "no background scan: the tuner has one front end");
}

ScopedAStatus BroadcastRadio::stopProgramListUpdates() { return ScopedAStatus::ok(); }

ScopedAStatus BroadcastRadio::isConfigFlagSet(ConfigFlag /*flag*/, bool* /*out*/) {
    return error(Result::NOT_SUPPORTED, "no config flags");
}

ScopedAStatus BroadcastRadio::setConfigFlag(ConfigFlag /*flag*/, bool /*value*/) {
    return error(Result::NOT_SUPPORTED, "no config flags");
}

ScopedAStatus BroadcastRadio::setParameters(const std::vector<VendorKeyValue>& parameters,
                                            std::vector<VendorKeyValue>* out) {
    std::vector<::tef668x::KeyValue> in;
    for (const auto& kv : parameters) in.push_back({kv.key, kv.value});
    *out = toAidl(runSync<std::vector<::tef668x::KeyValue>>([this, in] { return core_.setParameters(in); }));
    return ScopedAStatus::ok();
}

ScopedAStatus BroadcastRadio::getParameters(const std::vector<std::string>& keys,
                                            std::vector<VendorKeyValue>* out) {
    *out = toAidl(runSync<std::vector<::tef668x::KeyValue>>([this, keys] { return core_.getParameters(keys); }));
    return ScopedAStatus::ok();
}

ScopedAStatus BroadcastRadio::registerAnnouncementListener(
        const std::shared_ptr<IAnnouncementListener>& /*listener*/,
        const std::vector<AnnouncementType>& /*enabled*/, std::shared_ptr<ICloseHandle>* out) {
    *out = nullptr;
    return error(Result::NOT_SUPPORTED, "announcements are not supported");
}

}  // namespace aidl::android::hardware::broadcastradio
