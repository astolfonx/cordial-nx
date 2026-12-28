// native/pipewire_backend.h over audout, so that native/opensles.cpp plays
// here unchanged. audout takes one stream of 48 kHz stereo 16-bit; every
// player is resampled and mixed into it.
#include "pipewire_backend.h"

#include <malloc.h>
#include <switch.h>

#include <algorithm>
#include <cstring>
#include <thread>

#include "witchbrew_log.h"

extern "C" {
#include "witchbrew.h"
}

extern "C" int witchbrew_audio_backend_is_aaudio(void) { return 0; }  // OpenSL ES, always

namespace witchbrew::audio {
namespace {
constexpr uint32_t kRate = 48000, kFrames = 480, kBuffers = 4;
constexpr const char* kSink = "audout";

struct Player {
    std::mutex lock;
    std::deque<testing::PendingBuffer> pending;
    uint32_t rate = 0, channels = 0, bytes = 0, max = 0, index = 0;
    bool open = false, active = false, muted = false;
    float volume = 1;
    double at = 0;  // position between `last` and `next`, in source frames
    float last[2] = {}, next[2] = {};
    PlaybackStream::DrainCallback drain = nullptr;
    void* user = nullptr;

    // One source frame, or false when the queue is dry.
    bool pull(float* out, std::vector<void*>& drained) {
        if (pending.empty()) return false;
        auto& b = pending.front();
        for (uint32_t c = 0; c < channels; c++) {
            const uint8_t* s = b.data + b.offset + c * bytes;
            float v;
            if (bytes == 1) v = (*s - 128) / 128.0f;
            else if (bytes == 2) { int16_t i; memcpy(&i, s, 2); v = i / 32768.0f; }
            else { int32_t i; memcpy(&i, s, 4); v = i / 2147483648.0f; }
            out[c] = v;
        }
        if (channels == 1) out[1] = out[0];
        b.offset += channels * bytes;
        if (b.offset + channels * bytes > b.size) {
            drained.push_back(b.context);
            pending.pop_front();
        }
        return true;
    }

    void mix(float* out, std::vector<void*>& drained) {
        const double step = double(rate) / kRate;
        const float gain = muted ? 0 : volume;
        for (uint32_t i = 0; i < kFrames; i++) {
            for (at += step; at >= 1; at -= 1) {
                memcpy(last, next, sizeof last);
                if (!pull(next, drained)) next[0] = next[1] = 0;
            }
            for (int c = 0; c < 2; c++) out[i * 2 + c] += gain * (last[c] + (next[c] - last[c]) * float(at));
        }
    }
};

std::mutex g_players_lock;  // before any player's own lock
std::vector<Player*>& players() {
    static std::vector<Player*> v;
    return v;
}

void mixer() {
    guest_attach();  // the drain callback is the engine's code
    static AudioOutBuffer buffers[kBuffers];
    const size_t bytes = kFrames * 2 * sizeof(int16_t);
    for (auto& b : buffers) {
        b.buffer = memalign(0x1000, 0x1000);
        if (!b.buffer) fatal_("no memory for sound");
        memset(b.buffer, 0, 0x1000);
        b.buffer_size = 0x1000;
        b.data_size = bytes;
        audoutAppendAudioOutBuffer(&b);
    }
    float sum[kFrames * 2];
    std::vector<void*> drained;
    for (;;) {
        AudioOutBuffer* done = nullptr;
        u32 n = 0;
        if (R_FAILED(audoutWaitPlayFinish(&done, &n, 1000000000)) || !n) continue;
        memset(sum, 0, sizeof sum);
        {
            // Held across the callbacks, so that close() cannot return, and the
            // player be freed, while one of its callbacks runs.
            std::lock_guard<std::mutex> all(g_players_lock);
            for (auto* p : players()) {
                PlaybackStream::DrainCallback cb;
                void* user;
                drained.clear();
                {
                    std::lock_guard<std::mutex> one(p->lock);
                    if (!p->active) continue;
                    p->mix(sum, drained);
                    cb = p->drain, user = p->user;
                }
                if (cb) for (void* c : drained) cb(c, user);
            }
        }
        auto* out = static_cast<int16_t*>(done->buffer);
        for (size_t i = 0; i < kFrames * 2; i++) {
            float v = sum[i] < -1 ? -1 : sum[i] > 1 ? 1 : sum[i];
            out[i] = int16_t(v * 32767);
        }
        armDCacheFlush(out, bytes);
        done->data_size = bytes;
        audoutAppendAudioOutBuffer(done);
    }
}

bool start() {
    static const bool ok = [] {
        Result rc = audoutInitialize();
        if (R_SUCCEEDED(rc)) rc = audoutStartAudioOut();
        if (R_FAILED(rc)) {
            logf_("no sound: audout: %#x", rc);
            return false;
        }
        std::thread(mixer).detach();
        return true;
    }();
    return ok;
}
}  // namespace

struct PlaybackStream::Impl : Player {};
PlaybackStream::PlaybackStream() : impl_(new Impl) {}
PlaybackStream::~PlaybackStream() {
    close();
    delete impl_;
}
bool PlaybackStream::open(uint32_t rate, uint32_t channels, uint32_t bits, uint32_t container, bool big_endian,
                          uint32_t max_pending, const std::string&) {
    if (!rate || channels < 1 || channels > 2 || bits != container || (bits != 8 && bits != 16 && bits != 32) ||
        (big_endian && bits != 8) || !start()) {
        logf_("no player for %u Hz, %u channels, %u bits in %u%s", rate, channels, bits, container, big_endian ? ", big-endian" : "");
        return false;
    }
    close();
    std::lock_guard<std::mutex> all(g_players_lock);
    impl_->rate = rate, impl_->channels = channels, impl_->bytes = bits / 8, impl_->max = max_pending;
    impl_->index = 0, impl_->at = 0, impl_->open = true;
    memset(impl_->last, 0, sizeof impl_->last), memset(impl_->next, 0, sizeof impl_->next);
    players().push_back(impl_);
    return true;
}
void PlaybackStream::close() {
    std::lock_guard<std::mutex> all(g_players_lock);
    auto& v = players();
    v.erase(std::remove(v.begin(), v.end(), impl_), v.end());
    std::lock_guard<std::mutex> one(impl_->lock);
    impl_->pending.clear();
    impl_->open = impl_->active = false;
}
bool PlaybackStream::enqueue(const void* data, uint32_t size, void* context) {
    std::lock_guard<std::mutex> one(impl_->lock);
    if (!impl_->open || impl_->pending.size() >= impl_->max || size < impl_->channels * impl_->bytes) return false;
    impl_->pending.push_back({static_cast<const uint8_t*>(data), size, 0, context});
    impl_->index++;
    return true;
}
void PlaybackStream::clear() {
    std::lock_guard<std::mutex> one(impl_->lock);
    impl_->pending.clear();
    impl_->index = 0;
}
void PlaybackStream::set_drain_callback(DrainCallback cb, void* user) {
    std::lock_guard<std::mutex> one(impl_->lock);
    impl_->drain = cb, impl_->user = user;
}
void PlaybackStream::set_active(bool on) {
    std::lock_guard<std::mutex> one(impl_->lock);
    impl_->active = on && impl_->open;
}
void PlaybackStream::set_volume_linear(float v) {
    std::lock_guard<std::mutex> one(impl_->lock);
    impl_->volume = v;
}
void PlaybackStream::set_mute(bool m) {
    std::lock_guard<std::mutex> one(impl_->lock);
    impl_->muted = m;
}
PlaybackStream::QueueState PlaybackStream::state() const {
    std::lock_guard<std::mutex> one(impl_->lock);
    return {uint32_t(impl_->pending.size()), impl_->index};
}

// opensles.cpp asks this before handing out an engine.
bool pipewire_available() { return start(); }
bool host_backend_available() { return start(); }
const char* host_backend_name() { return kSink; }
const char* effective_backend_name() { return kSink; }

std::vector<DeviceInfo> enumerate_devices() {
    DeviceInfo d;
    d.id = 1;
    d.node_name = kSink;
    d.description = "Nintendo Switch";
    d.is_default = true;
    return start() ? std::vector<DeviceInfo>{d} : std::vector<DeviceInfo>{};
}
std::string configured_output_device() { return {}; }
std::string configured_input_device() { return {}; }
std::string resolve_input_target(const std::string&) { return {}; }
std::string resolve_output_target(const std::string&) { return {}; }

// The console has no microphone of its own, and one in a headset is not read.
struct CaptureStream::Impl {};
CaptureStream::CaptureStream() : impl_(nullptr) {}
CaptureStream::~CaptureStream() {}
bool CaptureStream::open(uint32_t, uint32_t, const std::string&) { return false; }
void CaptureStream::close() {}
bool CaptureStream::is_open() const { return false; }
bool CaptureStream::failed() const { return true; }
uint32_t CaptureStream::read(void*, uint32_t) { return 0; }
uint64_t CaptureStream::dropped_bytes() const { return 0; }
uint32_t active_capture_streams() { return 0; }
}  // namespace witchbrew::audio
