#include <livekit/livekit.h>

#include <Windows.h>
#include <mmsystem.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>
#include <variant>

using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

namespace {
constexpr int width = 320;
constexpr int height = 180;
constexpr int rate = 48000;
constexpr int samplesPerFrame = 480;

std::string requiredEnv(const char* name)
{
    const char* value = std::getenv(name);
    if (!value || !*value) throw std::runtime_error(std::string("Missing environment variable: ") + name);
    return value;
}

struct Metrics {
    std::atomic<std::uint64_t> videoFrames{0};
    std::atomic<std::uint64_t> videoChanges{0};
    std::atomic<std::uint64_t> audioSamples{0};
    std::atomic<std::uint64_t> audioSquares{0};
    std::atomic<std::uint64_t> invalidFrames{0};
    std::atomic<unsigned> lastPixel{0};

    void video(const livekit::VideoFrame& frame)
    {
        if (frame.width() != width || frame.height() != height || frame.dataSize() < width * height * 4) {
            if (invalidFrames.load() < 3) std::cerr << "Received video shape: " << frame.width() << 'x'
                << frame.height() << " bytes=" << frame.dataSize() << " type=" << int(frame.type()) << '\n';
            ++invalidFrames;
            return;
        }
        const auto* data = frame.data();
        const unsigned pixel = (unsigned(data[0]) << 16) | (unsigned(data[1]) << 8) | data[2];
        if (lastPixel.exchange(pixel) != pixel) ++videoChanges;
        ++videoFrames;
    }

    void audio(const livekit::AudioFrame& frame)
    {
        if (frame.sampleRate() != rate || frame.numChannels() != 1) {
            if (invalidFrames.load() < 3) std::cerr << "Received audio shape: " << frame.sampleRate()
                << "Hz channels=" << frame.numChannels() << " samples=" << frame.totalSamples() << '\n';
            ++invalidFrames;
            return;
        }
        std::uint64_t squares = 0;
        for (const auto sample : frame.data()) {
            const auto value = static_cast<std::int64_t>(sample);
            squares += static_cast<std::uint64_t>(value * value);
        }
        audioSquares += squares;
        audioSamples += frame.totalSamples();
    }

    bool report(const char* peer) const
    {
        const auto samples = audioSamples.load();
        const double rms = samples ? std::sqrt(double(audioSquares.load()) / double(samples)) : 0.0;
        std::cout << peer << " received: video=" << videoFrames << " changes=" << videoChanges
                  << " PCM_samples=" << samples << " audio_RMS=" << rms
                  << " invalid=" << invalidFrames << '\n';
        return videoFrames >= 30 && videoChanges >= 10 && samples >= rate && rms > 100.0 && invalidFrames == 0;
    }
};

struct CompletionDelegate : livekit::RoomDelegate {
    std::atomic<bool> peerReady{false};
    std::atomic<bool> peerFinished{false};

    void onUserPacketReceived(livekit::Room&, const livekit::UserDataPacketEvent& event) override
    {
        if (event.topic == "smartmeet-probe-finished" && event.data == std::vector<std::uint8_t>{1}) {
            peerFinished = true;
        }
        if (event.topic == "smartmeet-probe-ready" && event.data == std::vector<std::uint8_t>{1}) {
            peerReady = true;
        }
    }
};

void peerBarrier(livekit::Room& room, const std::string& identity,
                 const std::string& topic, const std::atomic<bool>& received)
{
    auto participant = room.localParticipant().lock();
    if (!participant) throw std::runtime_error("Participant disconnected before the test barrier");
    participant->publishData({1}, true, {identity}, topic);
    const auto deadline = Clock::now() + 10s;
    while (!received.load()) {
        if (Clock::now() >= deadline) throw std::runtime_error("Peer test barrier timed out: " + topic);
        std::this_thread::sleep_for(10ms);
    }
}

void receivePeer(livekit::Room& room, const std::string& identity, Metrics& metrics)
{
    livekit::VideoStream::Options videoOptions;
    videoOptions.capacity = 2;
    videoOptions.format = livekit::VideoBufferType::RGBA;
    room.setOnVideoFrameCallback(identity, "probe_video",
        [&metrics](const livekit::VideoFrame& frame, std::int64_t) { metrics.video(frame); }, videoOptions);
    livekit::AudioStream::Options audioOptions;
    audioOptions.capacity = 10;
    room.setOnAudioFrameCallback(identity, "probe_audio",
        [&metrics](const livekit::AudioFrame& frame) { metrics.audio(frame); }, audioOptions);
}

bool selectedUdp(const std::vector<livekit::RtcStats>& records, const char* peer)
{
    if (std::getenv("SMARTMEET_RTC_DEBUG_STATS")) {
        for (const auto& record : records) {
            if (const auto* candidate = std::get_if<livekit::RtcLocalCandidateStats>(&record.stats)) {
                std::cout << peer << " local candidate: " << candidate->rtc.id << ' '
                          << candidate->candidate.address << ':' << candidate->candidate.port
                          << ' ' << candidate->candidate.protocol << '\n';
            }
            if (const auto* candidate = std::get_if<livekit::RtcRemoteCandidateStats>(&record.stats)) {
                std::cout << peer << " remote candidate: " << candidate->rtc.id << ' '
                          << candidate->candidate.address << ':' << candidate->candidate.port
                          << ' ' << candidate->candidate.protocol << '\n';
            }
        }
    }
    for (const auto& record : records) {
        const auto* transport = std::get_if<livekit::RtcTransportStats>(&record.stats);
        if (!transport || transport->transport.selected_candidate_pair_id.empty()) continue;
        for (const auto& candidateRecord : records) {
            const auto* pair = std::get_if<livekit::RtcCandidatePairStats>(&candidateRecord.stats);
            if (!pair || pair->rtc.id != transport->transport.selected_candidate_pair_id) continue;
            for (const auto& remoteRecord : records) {
                const auto* remote = std::get_if<livekit::RtcRemoteCandidateStats>(&remoteRecord.stats);
                if (!remote || remote->rtc.id != pair->candidate_pair.remote_candidate_id) continue;
                std::cout << peer << " selected ICE: " << remote->candidate.protocol << ' '
                          << remote->candidate.address << ':' << remote->candidate.port
                          << " sent=" << pair->candidate_pair.bytes_sent
                          << " received=" << pair->candidate_pair.bytes_received << '\n';
                // ICE can select a mapped/peer-reflexive endpoint. The server
                // listening port is checked separately by the UDP capture helper.
                if (remote->candidate.protocol == "udp"
                    && pair->candidate_pair.bytes_sent > 0 && pair->candidate_pair.bytes_received > 0) return true;
            }
        }
    }
    return false;
}

bool encodedCodec(const std::vector<livekit::RtcStats>& records, const char* peer, const std::string& requested)
{
    for (const auto& record : records) {
        const auto* outbound = std::get_if<livekit::RtcOutboundRtpStats>(&record.stats);
        if (!outbound || outbound->stream.kind != "video" || !outbound->outbound.frames_encoded) continue;
        for (const auto& codecRecord : records) {
            const auto* codec = std::get_if<livekit::RtcCodecStats>(&codecRecord.stats);
            if (!codec || codec->rtc.id != outbound->stream.codec_id) continue;
            std::cout << peer << " actual encoder: " << codec->codec.mime_type
                      << " frames=" << outbound->outbound.frames_encoded << '\n';
            const auto expected = requested == "h264" ? "video/H264" : "video/VP8";
            if (codec->codec.mime_type == expected) return true;
        }
    }
    return false;
}

bool transportEvidence(livekit::Room& room, const char* peer, const std::string& codec)
{
    auto future = room.getStats();
    if (future.wait_for(5s) != std::future_status::ready) throw std::runtime_error("RTC stats timed out");
    const auto stats = future.get();
    const bool udp = selectedUdp(stats.publisher_stats, peer) || selectedUdp(stats.subscriber_stats, peer);
    const bool encoding = encodedCodec(stats.publisher_stats, peer, codec)
                          || encodedCodec(stats.subscriber_stats, peer, codec);
    return udp && encoding;
}

struct Sources {
    std::shared_ptr<livekit::VideoSource> video = std::make_shared<livekit::VideoSource>(width, height);
    std::shared_ptr<livekit::AudioSource> audio = std::make_shared<livekit::AudioSource>(rate, 1, 0);
    std::shared_ptr<livekit::LocalVideoTrack> videoTrack;
    std::shared_ptr<livekit::LocalAudioTrack> audioTrack;

    void publish(livekit::Room& room, livekit::VideoCodec codec)
    {
        auto participant = room.localParticipant().lock();
        if (!participant) throw std::runtime_error("Local participant is unavailable");
        videoTrack = livekit::LocalVideoTrack::createLocalVideoTrack("probe_video", video);
        livekit::TrackPublishOptions videoOptions;
        videoOptions.source = livekit::TrackSource::SOURCE_CAMERA;
        videoOptions.video_codec = codec;
        videoOptions.video_encoding = livekit::VideoEncodingOptions{600000, 15.0};
        videoOptions.simulcast = false;
        videoOptions.video_encoder = livekit::VideoEncoderBackend::Software;
        participant->publishTrack(videoTrack, videoOptions);
        audioTrack = livekit::LocalAudioTrack::createLocalAudioTrack("probe_audio", audio);
        livekit::TrackPublishOptions audioOptions;
        audioOptions.source = livekit::TrackSource::SOURCE_MICROPHONE;
        audioOptions.audio_encoding = livekit::AudioEncodingOptions{32000};
        audioOptions.dtx = false;
        participant->publishTrack(audioTrack, audioOptions);
    }

    void pcm(int tick, int offset)
    {
        auto frame = livekit::AudioFrame::create(rate, 1, samplesPerFrame);
        constexpr double tau = 6.283185307179586;
        for (int i = 0; i < samplesPerFrame; ++i) {
            const double position = double(tick * samplesPerFrame + i) / rate;
            frame.data()[i] = static_cast<std::int16_t>(4000 * std::sin(tau * (440 + offset) * position));
        }
        audio->captureFrame(frame, 200);
    }

    void picture(int count, int offset)
    {
        auto frame = livekit::VideoFrame::create(width, height, livekit::VideoBufferType::RGBA);
        auto* data = frame.data();
        for (int y = 0; y < height; ++y) {
            for (int x = 0; x < width; ++x) {
                const auto index = (y * width + x) * 4;
                data[index] = static_cast<std::uint8_t>(20 + (count * 3 + offset) % 220);
                data[index + 1] = static_cast<std::uint8_t>((x + count) % 230);
                data[index + 2] = static_cast<std::uint8_t>((y + offset) % 230);
                data[index + 3] = 255;
            }
        }
        const auto now = std::chrono::duration_cast<std::chrono::microseconds>(Clock::now().time_since_epoch()).count();
        video->captureFrame(frame, now);
    }

    void stop(livekit::Room& room)
    {
        if (auto participant = room.localParticipant().lock()) {
            if (videoTrack) participant->unpublishTrack(videoTrack->sid());
            if (audioTrack) participant->unpublishTrack(audioTrack->sid());
        }
        videoTrack.reset();
        audioTrack.reset();
        video.reset();
        audio.reset();
    }
};

int probe()
{
    const auto url = requiredEnv("SMARTMEET_RTC_URL");
    const auto role = requiredEnv("SMARTMEET_RTC_PEER");
    const bool firstPeer = role == "A";
    const auto peerIdentity = requiredEnv(firstPeer ? "SMARTMEET_RTC_ID_B" : "SMARTMEET_RTC_ID_A");
    const auto codecName = requiredEnv("SMARTMEET_RTC_CODEC");
    const auto codec = codecName == "h264" ? livekit::VideoCodec::H264 : livekit::VideoCodec::VP8;
    const int duration = std::clamp(std::stoi(requiredEnv("SMARTMEET_RTC_SECONDS")), 5, 60);
    CompletionDelegate completion;
    Metrics metrics;
    livekit::Room room;
    room.setDelegate(&completion);
    livekit::RoomOptions options;
    options.auto_subscribe = true;
    options.connect_timeout = 5s;
    options.join_retries = 1;
    if (!room.connect(url, requiredEnv(firstPeer ? "SMARTMEET_RTC_TOKEN_A" : "SMARTMEET_RTC_TOKEN_B"), options)) {
        throw std::runtime_error("Native SDK room connection failed");
    }
    const auto peerDeadline = Clock::now() + 10s;
    while (!room.remoteParticipant(peerIdentity).lock()) {
        if (Clock::now() >= peerDeadline) throw std::runtime_error("The other native process did not join");
        std::this_thread::sleep_for(50ms);
    }
    receivePeer(room, peerIdentity, metrics);
    peerBarrier(room, peerIdentity, "smartmeet-probe-ready", completion.peerReady);
    Sources sources;
    sources.publish(room, codec);
    std::cout << role << " connected; publishing " << codecName << " and 48kHz mono PCM\n";
    const auto start = Clock::now();
    auto nextVideo = start;
    int videoCount = 0;
    for (int tick = 0; tick < duration * 100; ++tick) {
        sources.pcm(tick, firstPeer ? 0 : 110);
        if (Clock::now() >= nextVideo) {
            sources.picture(videoCount, firstPeer ? 0 : 64);
            ++videoCount;
            nextVideo += 66667us;
        }
        std::this_thread::sleep_until(start + (tick + 1) * 10ms);
    }
    const bool media = metrics.report(role.c_str());
    const bool udp = transportEvidence(room, role.c_str(), codecName);
    // Keep both publishers alive until each process has taken its measurements.
    // Unpublishing can produce terminal placeholder frames for the other peer.
    peerBarrier(room, peerIdentity, "smartmeet-probe-finished", completion.peerFinished);
    room.clearOnVideoFrameCallback(peerIdentity, "probe_video");
    room.clearOnAudioFrameCallback(peerIdentity, "probe_audio");
    sources.stop(room);
    room.disconnect();
    if (!(media && udp)) throw std::runtime_error("Media or selected UDP transport checks failed");
    std::cout << "PASS: bidirectional external video/PCM, decoded frames and selected UDP transport\n";
    return 0;
}
} // namespace

int main()
{
    timeBeginPeriod(1);
    livekit::initialize(livekit::LogLevel::Warn);
    int result = 1;
    try {
        result = probe();
    } catch (const std::exception& error) {
        std::cerr << "Probe failed: " << error.what() << '\n';
    }
    livekit::shutdown();
    timeEndPeriod(1);
    return result;
}
