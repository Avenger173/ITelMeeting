#include "rtc_bridge.h"
#include <livekit/livekit.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <mutex>
#include <map>
#include <thread>
#include <vector>

using namespace std::chrono_literals;
namespace {
std::mutex runtimeMutex;
unsigned runtimeUsers = 0;
void acquireRuntime() {
    std::lock_guard<std::mutex> lock(runtimeMutex);
    if (!runtimeUsers) livekit::initialize(livekit::LogLevel::Error);
    ++runtimeUsers;
}
void releaseRuntime() {
    std::lock_guard<std::mutex> lock(runtimeMutex);
    if (!--runtimeUsers) livekit::shutdown();
}
struct Subscription {
    std::string identity, sid;
    std::shared_ptr<livekit::Track> track;
    std::shared_ptr<livekit::RemoteTrackPublication> publication;
};
struct Reader {
    std::string identity, sid;
    std::shared_ptr<livekit::VideoStream> video;
    std::shared_ptr<livekit::AudioStream> audio;
    std::thread thread;
    std::atomic<bool> received{false};
    std::chrono::steady_clock::time_point started = std::chrono::steady_clock::now();
    std::shared_ptr<livekit::RemoteTrackPublication> publication;
    void stop() {
        if (video) video->close();
        if (audio) audio->close();
        if (thread.joinable()) thread.join();
        video.reset(); audio.reset();
    }
    ~Reader() { stop(); }
};
struct Image { std::vector<uint8_t> pixels; int width = 0, height = 0; int64_t timestamp = 0; };
}

struct smrtc_context final : livekit::RoomDelegate {
    smrtc_options options;
    smrtc_callbacks cb;
    std::atomic<bool> quit{false}, disconnected{false};
    std::atomic<bool> publish{false}, audioOn{true}, videoOn{true};
    std::mutex mutex;
    std::condition_variable ready;
    Image image;
    std::deque<std::vector<int16_t>> pcm;
    std::vector<Subscription> subscriptions;
    std::vector<std::string> removedTracks, removedPeople;
    std::vector<std::unique_ptr<Reader>> readers;
    std::map<std::string, unsigned> videoRetries;
    std::map<std::string, std::shared_ptr<livekit::RemoteTrackPublication>> resubscribe;
    std::thread worker;
    std::shared_ptr<livekit::VideoSource> videoSource;
    std::shared_ptr<livekit::AudioSource> audioSource;
    std::shared_ptr<livekit::LocalVideoTrack> videoTrack;
    std::shared_ptr<livekit::LocalAudioTrack> audioTrack;

    smrtc_context(smrtc_options opts, smrtc_callbacks callbacks) : options(opts), cb(callbacks) {}
    void state(int value, const char *message) { if (cb.state) cb.state(cb.user, value, message); }

    // SDK delegates only enqueue control work. FFI close/disconnect and joins
    // happen on our worker, never recursively in the SDK event dispatcher.
    void onTrackSubscribed(livekit::Room&, const livekit::TrackSubscribedEvent& e) override {
        if (!e.track || !e.participant) return;
        std::lock_guard<std::mutex> lock(mutex);
        subscriptions.push_back({e.participant->identity(), e.track->sid(), e.track, e.publication});
        ready.notify_one();
    }
    void onTrackUnsubscribed(livekit::Room&, const livekit::TrackUnsubscribedEvent& e) override {
        if (!e.track) return;
        std::lock_guard<std::mutex> lock(mutex);
        removedTracks.push_back(e.track->sid()); ready.notify_one();
    }
    void onParticipantDisconnected(livekit::Room&, const livekit::ParticipantDisconnectedEvent& e) override {
        if (!e.participant) return;
        std::lock_guard<std::mutex> lock(mutex);
        removedPeople.push_back(e.participant->identity()); ready.notify_one();
    }
    void onDisconnected(livekit::Room&, const livekit::DisconnectedEvent&) override {
        disconnected = true; ready.notify_one();
    }

    void subscribe(const Subscription& item) {
        if (std::getenv("SMARTMEET_RTC_DEBUG")) std::fprintf(stderr, "RTC subscribe identity=%s kind=%d sid=%s\n", item.identity.c_str(), int(item.track->kind()), item.sid.c_str());
        for (const auto& r : readers) if (r->sid == item.sid) return;
        auto reader = std::make_unique<Reader>();
        reader->identity = item.identity; reader->sid = item.sid;
        reader->publication = item.publication;
        if (item.track->kind() == livekit::TrackKind::KIND_VIDEO) {
            livekit::VideoStream::Options opts;
            opts.capacity = 2; opts.format = livekit::VideoBufferType::RGBA;
            reader->video = livekit::VideoStream::fromTrack(item.track, opts);
            auto stream = reader->video;
            auto *status = reader.get();
            reader->thread = std::thread([this, stream, status, identity = item.identity] {
                try {
                    livekit::VideoFrameEvent event;
                    while (!quit && stream->read(event)) {
                        const auto& f = event.frame;
                        // WebRTC may emit a tiny end/mute placeholder when a
                        // publisher stops. Keep it out of the normal frame path.
                        if (!quit && cb.video && f.width() >= 16 && f.height() >= 16
                            && f.width() <= 3840 && f.height() <= 2160
                            && f.dataSize() >= size_t(f.width()) * f.height() * 4) {
                            status->received = true;
                            cb.video(cb.user, identity.c_str(), f.data(), f.width(), f.height(),
                                     f.width() * 4, event.timestamp_us);
                        }
                    }
                    if (std::getenv("SMARTMEET_RTC_DEBUG")) std::fprintf(stderr, "RTC video reader ended identity=%s\n", identity.c_str());
                } catch (...) { if (!quit) state(SMRTC_ERROR, "RTC video receive failed"); }
            });
        } else if (item.track->kind() == livekit::TrackKind::KIND_AUDIO) {
            livekit::AudioStream::Options opts; opts.capacity = 20;
            reader->audio = livekit::AudioStream::fromTrack(item.track, opts);
            auto stream = reader->audio;
            reader->thread = std::thread([this, stream, identity = item.identity] {
                try {
                    livekit::AudioFrameEvent event;
                    while (!quit && stream->read(event)) {
                        const auto& f = event.frame;
                        if (!quit && cb.audio) cb.audio(cb.user, identity.c_str(), f.data().data(),
                            f.samplesPerChannel(), f.sampleRate(), f.numChannels());
                    }
                } catch (...) { if (!quit) state(SMRTC_ERROR, "RTC audio receive failed"); }
            });
        } else return;
        readers.push_back(std::move(reader));
    }

    void stopPublishing(livekit::Room& room) {
        if (auto local = room.localParticipant().lock()) {
            if (videoTrack) local->unpublishTrack(videoTrack->sid());
            if (audioTrack) local->unpublishTrack(audioTrack->sid());
        }
        videoTrack.reset(); audioTrack.reset();
        videoSource.reset(); audioSource.reset();
    }
    void startPublishing(livekit::Room& room) {
        auto local = room.localParticipant().lock();
        if (!local) throw std::runtime_error("No local participant");
        videoSource = std::make_shared<livekit::VideoSource>(options.width, options.height);
        audioSource = std::make_shared<livekit::AudioSource>(48000, 1, 0);
        videoTrack = livekit::LocalVideoTrack::createLocalVideoTrack("camera", videoSource);
        livekit::TrackPublishOptions videoOpts;
        videoOpts.source = livekit::TrackSource::SOURCE_CAMERA;
        videoOpts.video_codec = livekit::VideoCodec::VP8;
        videoOpts.video_encoding = livekit::VideoEncodingOptions{uint64_t(options.bitrate), double(options.fps)};
        videoOpts.simulcast = false;
        videoOpts.video_encoder = livekit::VideoEncoderBackend::Software;
        local->publishTrack(videoTrack, videoOpts);
        audioTrack = livekit::LocalAudioTrack::createLocalAudioTrack("microphone", audioSource);
        livekit::TrackPublishOptions audioOpts;
        audioOpts.source = livekit::TrackSource::SOURCE_MICROPHONE;
        audioOpts.audio_encoding = livekit::AudioEncodingOptions{32000};
        local->publishTrack(audioTrack, audioOpts);
    }
    void run(std::string url, std::string token) {
        livekit::Room room;
        room.setDelegate(this);
        bool publishing = false;
        const char *failure = "RTC 连接媒体服务器/ICE 失败，请检查 SFU 媒体端口；详细原因见控制台";
        try {
            livekit::RoomOptions opts;
            opts.auto_subscribe = true; opts.connect_timeout = 8s; opts.join_retries = 1;
            const bool connected = room.connect(url, token, opts);
            std::fill(token.begin(), token.end(), '\0'); token.clear();
            if (!connected) throw std::runtime_error("Connect failed");
            if (!quit) state(SMRTC_CONNECTED, "RTC connected");
            bool lastAudio = true, lastVideo = true;
            while (!quit && !disconnected) {
                const bool wanted = publish;
                if (wanted != publishing) {
                    failure = "RTC 发布或停止媒体轨道失败，详细原因见控制台";
                    if (wanted) startPublishing(room); else stopPublishing(room);
                    publishing = wanted;
                    lastAudio = lastVideo = true;
                    state(publishing ? SMRTC_PUBLISHING : SMRTC_STOPPED_PUBLISHING,
                          publishing ? "RTC publishing" : "RTC receive only");
                }
                const bool a = audioOn, v = videoOn;
                if (audioTrack && a != lastAudio) { if (a) audioTrack->unmute(); else audioTrack->mute(); }
                if (videoTrack && v != lastVideo) { if (v) videoTrack->unmute(); else videoTrack->mute(); }
                lastAudio = a; lastVideo = v;
                Image next;
                std::deque<std::vector<int16_t>> audio;
                std::vector<Subscription> incoming;
                std::vector<std::string> tracks, people;
                {
                    std::unique_lock<std::mutex> lock(mutex);
                    ready.wait_for(lock, 5ms);
                    std::swap(next, image); audio.swap(pcm); incoming.swap(subscriptions);
                    tracks.swap(removedTracks); people.swap(removedPeople);
                }
                failure = "RTC 订阅远端媒体轨道失败，详细原因见控制台";
                for (const auto& item : incoming) subscribe(item);
                readers.erase(std::remove_if(readers.begin(), readers.end(), [&](const auto& r) {
                    return std::find(tracks.begin(), tracks.end(), r->sid) != tracks.end()
                        || std::find(people.begin(), people.end(), r->identity) != people.end();
                }), readers.end());
                for (const auto& sid : tracks) {
                    auto retry = resubscribe.find(sid);
                    if (retry != resubscribe.end()) {
                        retry->second->setSubscribed(true); resubscribe.erase(retry);
                    }
                }
                // Recover a subscription that never delivers its first frame.
                // Wait for the unsubscribe event before subscribing again; no
                // fixed startup sleeps or unbounded room reconnect loop.
                for (const auto& r : readers) {
                    if (r->video && !r->received && r->publication && !resubscribe.count(r->sid)
                        && std::chrono::steady_clock::now() - r->started > 3s && videoRetries[r->sid] < 2) {
                        ++videoRetries[r->sid];
                        resubscribe[r->sid] = r->publication;
                        r->publication->setSubscribed(false);
                    }
                }
                for (const auto& id : people) if (cb.removed) cb.removed(cb.user, id.c_str());
                if (publishing && v && !next.pixels.empty()) {
                    failure = "RTC 发送视频帧失败，详细原因见控制台";
                    auto frame = livekit::VideoFrame::create(next.width, next.height, livekit::VideoBufferType::RGBA);
                    std::memcpy(frame.data(), next.pixels.data(), next.pixels.size());
                    videoSource->captureFrame(frame, next.timestamp);
                }
                if (publishing && a) for (const auto& samples : audio) {
                    failure = "RTC 发送音频帧失败，详细原因见控制台";
                    auto frame = livekit::AudioFrame::create(48000, 1, 480);
                    std::copy(samples.begin(), samples.end(), frame.data().begin());
                    audioSource->captureFrame(frame, 100);
                }
            }
        } catch (...) {
            // SDK exception strings may include connection URLs; never expose tokens.
            if (!quit) state(SMRTC_ERROR, failure);
        }
        room.setDelegate(nullptr);
        readers.clear();
        resubscribe.clear();
        { std::lock_guard<std::mutex> lock(mutex); subscriptions.clear(); }
        // Whole-room teardown must not wait for track-unpublish acknowledgements:
        // admission may already be closed after business leave or server removal.
        // Disconnect cancels SDK operations; dropping local tracks releases them.
        try { room.disconnect(); } catch (...) {}
        videoTrack.reset(); audioTrack.reset();
        videoSource.reset(); audioSource.reset();
        state(SMRTC_CLOSED, "RTC closed");
    }
};

extern "C" {
uint32_t smrtc_abi_version() { return 1; }
smrtc_context *smrtc_create(const char *url, const char *token, smrtc_options opts, smrtc_callbacks cb) {
    if (!url || !token || !*url || !*token || opts.width < 16 || opts.width > 1920
        || opts.height < 16 || opts.height > 1080 || opts.fps < 1 || opts.fps > 60
        || opts.bitrate < 100000 || opts.bitrate > 10000000) return nullptr;
    bool acquired = false;
    try {
        acquireRuntime(); acquired = true;
        auto context = std::make_unique<smrtc_context>(opts, cb);
        context->worker = std::thread(&smrtc_context::run, context.get(), std::string(url), std::string(token));
        return context.release();
    } catch (...) { if (acquired) releaseRuntime(); return nullptr; }
}
void smrtc_destroy(smrtc_context *c) {
    if (!c) return;
    c->quit = true; c->ready.notify_all();
    if (c->worker.joinable()) c->worker.join();
    delete c; releaseRuntime();
}
void smrtc_set_media(smrtc_context *c, int publish, int audio, int video) {
    if (!c) return;
    c->publish = publish != 0; c->audioOn = audio != 0; c->videoOn = video != 0;
    c->ready.notify_one();
}
void smrtc_video(smrtc_context *c, const uint8_t *rgba, int w, int h, int stride, int64_t ts) {
    if (!c || !rgba || !c->publish || !c->videoOn || w <= 0 || h <= 0
        || w > 1920 || h > 1080 || stride < w * 4) return;
    try {
        Image frame; frame.width = w; frame.height = h; frame.timestamp = ts;
        frame.pixels.resize(size_t(w) * h * 4);
        for (int y = 0; y < h; ++y) std::memcpy(frame.pixels.data() + size_t(y) * w * 4, rgba + size_t(y) * stride, w * 4);
        std::lock_guard<std::mutex> lock(c->mutex); std::swap(c->image, frame); c->ready.notify_one();
    } catch (...) {}
}
void smrtc_audio(smrtc_context *c, const int16_t *pcm, int samples) {
    if (!c || !pcm || samples != 480 || !c->publish || !c->audioOn) return;
    try {
        std::lock_guard<std::mutex> lock(c->mutex);
        if (c->pcm.size() >= 20) c->pcm.pop_front();
        c->pcm.emplace_back(pcm, pcm + samples); c->ready.notify_one();
    } catch (...) {}
}
}
