#include "rtcsession.h"
#include "native/rtc_bridge.h"
#include <QAudioSink>
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QLibrary>
#include <QMediaDevices>
#include <QMutex>
#include <QMutexLocker>
#include <QTimer>
#include <QThread>
#include <algorithm>
#include <deque>
#include <map>
extern "C" {
#include <libswresample/swresample.h>
}

namespace {
struct Resampler {
    SwrContext *ctx = nullptr;
    int rate = 0, channels = 0, output = 0;
    ~Resampler() { swr_free(&ctx); }
    void reset() { swr_free(&ctx); rate = channels = output = 0; }
    QByteArray convert(const QByteArray& input, int sr, int ch, int out) {
        if (input.isEmpty() || sr < 8000 || sr > 192000 || ch < 1 || ch > 2 || input.size() % (2 * ch)) return {};
        if (!ctx || rate != sr || channels != ch || output != out) {
            reset(); AVChannelLayout source{}, dest = AV_CHANNEL_LAYOUT_MONO;
            av_channel_layout_default(&source, ch);
            const int result = swr_alloc_set_opts2(&ctx, &dest, AV_SAMPLE_FMT_S16, out,
                                                   &source, AV_SAMPLE_FMT_S16, sr, 0, nullptr);
            av_channel_layout_uninit(&source);
            if (result < 0 || swr_init(ctx) < 0) { reset(); return {}; }
            rate = sr; channels = ch; output = out;
        }
        const int count = int(input.size() / (ch * 2));
        const int capacity = int(av_rescale_rnd(swr_get_delay(ctx, sr) + count, out, sr, AV_ROUND_UP));
        QByteArray data(capacity * 2, Qt::Uninitialized);
        uint8_t *dst[] = {reinterpret_cast<uint8_t*>(data.data())};
        const uint8_t *src[] = {reinterpret_cast<const uint8_t*>(input.constData())};
        const int n = swr_convert(ctx, dst, capacity, src, count);
        if (n < 0) return {};
        data.resize(n * 2); return data;
    }
};
struct Audio { QByteArray bytes; int rate, channels; };
struct Inbox {
    QMutex mutex;
    bool accepting = true;
    QHash<QString, QImage> images;
    QHash<QString, std::deque<Audio>> audio;
    std::deque<std::pair<int, QString>> states;
    QStringList removed;
};
struct Speaker {
    std::unique_ptr<QAudioSink> sink;
    QIODevice *io = nullptr;
    QByteArray pending;
    int rate = 0, channels = 0;
    Resampler record;
};
// QThread avoids std::async's dependency on the host's older Debug CRT mutex
// implementation. The SDK itself stays on the Release runtime behind the ABI.
struct Retirement final : QThread {
    smrtc_context *context;
    std::shared_ptr<Inbox> inbox;
    decltype(&smrtc_destroy) destroy;
    Retirement(smrtc_context *c, std::shared_ptr<Inbox> b, decltype(destroy) fn)
        : context(c), inbox(std::move(b)), destroy(fn) {}
    void run() override { destroy(context); }
};
}

struct RtcSession::Impl {
    QLibrary library;
    decltype(&smrtc_create) create = nullptr;
    decltype(&smrtc_destroy) destroy = nullptr;
    decltype(&smrtc_set_media) media = nullptr;
    decltype(&smrtc_video) video = nullptr;
    decltype(&smrtc_audio) audio = nullptr;
    mutable QMutex mutex;
    smrtc_context *context = nullptr;
    std::shared_ptr<Inbox> inbox;
    std::vector<std::unique_ptr<Retirement>> retiring;
    Resampler capture;
    QByteArray pendingCapture;
    QElapsedTimer clock;
    QTimer timer;
    bool playback = true;
    bool joining = false, wantPublish = false, wantAudio = true, wantVideo = true;
    quint64 generation = 0;
    std::map<QString, std::unique_ptr<Speaker>> speakers;

    bool load() {
        if (create) return true;
        library.setFileName(QDir(QCoreApplication::applicationDirPath()).filePath("smartmeet_rtc_bridge"));
        library.setLoadHints(QLibrary::PreventUnloadHint);
        if (!library.load()) return false;
        const auto version = reinterpret_cast<decltype(&smrtc_abi_version)>(library.resolve("smrtc_abi_version"));
        if (!version || version() != 1) return false;
        create = reinterpret_cast<decltype(create)>(library.resolve("smrtc_create"));
        destroy = reinterpret_cast<decltype(destroy)>(library.resolve("smrtc_destroy"));
        media = reinterpret_cast<decltype(media)>(library.resolve("smrtc_set_media"));
        video = reinterpret_cast<decltype(video)>(library.resolve("smrtc_video"));
        audio = reinterpret_cast<decltype(audio)>(library.resolve("smrtc_audio"));
        if (!create || !destroy || !media || !video || !audio) { create = nullptr; return false; }
        return true;
    }
};

RtcSession::RtcSession(QObject *parent) : QObject(parent), d(std::make_unique<Impl>()) {
    d->clock.start(); d->timer.setInterval(10);
    connect(&d->timer, &QTimer::timeout, this, &RtcSession::drain);
}
RtcSession::~RtcSession() {
    leave();
    // Shutdown joins callbacks before freeing their mailbox or unloading the SDK.
    for (auto& thread : d->retiring) thread->wait();
}
bool RtcSession::isActive() const { QMutexLocker lock(&d->mutex); return d->joining || d->context != nullptr; }

bool RtcSession::join(const QString& url, const QString& token) {
    leave();
    if (!d->load()) { emit errorOccurred(QStringLiteral("RTC 组件未安装或版本不匹配，请检查构建选项与 DLL")); return false; }
    { QMutexLocker lock(&d->mutex); d->joining = true; }
    beginJoin(url, token, d->generation);
    return isActive();
}
void RtcSession::beginJoin(const QString& url, const QString& token, quint64 generation) {
    if (generation != d->generation) return;
    // An old in-flight connect must finish before reusing the same identity,
    // otherwise its late join can evict the newer connection on the SFU.
    if (std::any_of(d->retiring.begin(), d->retiring.end(), [](const auto& t) { return !t->isFinished(); })) {
        QTimer::singleShot(20, this, [this, url, token, generation] { beginJoin(url, token, generation); });
        return;
    }
    auto inbox = std::make_shared<Inbox>();
    smrtc_callbacks callbacks{}; callbacks.user = inbox.get();
    callbacks.state = [](void *user, int state, const char *msg) {
        auto& b = *static_cast<Inbox*>(user); QMutexLocker lock(&b.mutex);
        if (b.accepting && b.states.size() < 32) b.states.emplace_back(state, QString::fromUtf8(msg));
    };
    callbacks.video = [](void *user, const char *identity, const uint8_t *rgba, int w, int h, int stride, int64_t) {
        auto& b = *static_cast<Inbox*>(user); QMutexLocker lock(&b.mutex);
        const QString id = QString::fromUtf8(identity);
        if (b.accepting && (b.images.contains(id) || b.images.size() < 16))
            b.images.insert(id, QImage(rgba, w, h, stride, QImage::Format_RGBA8888).copy());
    };
    callbacks.audio = [](void *user, const char *identity, const int16_t *pcm, int n, int sr, int ch) {
        if (n <= 0 || n > sr / 5 || ch < 1 || ch > 2) return;
        auto& b = *static_cast<Inbox*>(user); QMutexLocker lock(&b.mutex);
        const QString id = QString::fromUtf8(identity);
        if (!b.accepting || (!b.audio.contains(id) && b.audio.size() >= 16)) return;
        auto& queue = b.audio[id];
        // Bound by duration rather than packet count (SDK packets can vary).
        int samples = n;
        for (const auto& a : queue) samples += int(a.bytes.size() / (2 * a.channels));
        while (!queue.empty() && samples > sr / 5) {
            samples -= int(queue.front().bytes.size() / (2 * queue.front().channels)); queue.pop_front();
        }
        queue.push_back({QByteArray(reinterpret_cast<const char*>(pcm), n * ch * 2), sr, ch});
    };
    callbacks.removed = [](void *user, const char *identity) {
        auto& b = *static_cast<Inbox*>(user); QMutexLocker lock(&b.mutex);
        if (b.accepting && b.removed.size() < 32) b.removed.push_back(QString::fromUtf8(identity));
    };
    {
        QMutexLocker lock(&d->mutex);
        d->inbox = inbox;
        d->context = d->create(url.toUtf8().constData(), token.toUtf8().constData(), {1280, 720, 30, 2200000}, callbacks);
        d->joining = false;
        if (d->context) d->media(d->context, d->wantPublish, d->wantAudio, d->wantVideo);
    }
    if (!isActive()) { d->inbox.reset(); emit errorOccurred(QStringLiteral("RTC 初始化失败")); return; }
    d->timer.start();
}
void RtcSession::leave() {
    d->timer.stop();
    {
        QMutexLocker lock(&d->mutex);
        ++d->generation; d->joining = false; d->wantPublish = false;
        if (d->context) {
            auto inbox = std::move(d->inbox);
            { QMutexLocker boxLock(&inbox->mutex); inbox->accepting = false; }
            auto context = d->context; auto destroy = d->destroy;
            d->context = nullptr;
            auto thread = std::make_unique<Retirement>(context, inbox, destroy);
            thread->start(); d->retiring.push_back(std::move(thread));
        }
        d->capture.reset(); d->pendingCapture.clear();
    }
    d->speakers.clear();
    d->retiring.erase(std::remove_if(d->retiring.begin(), d->retiring.end(), [](auto& f) {
        return f->isFinished();
    }), d->retiring.end());
}
void RtcSession::setMedia(bool publish, bool a, bool v) {
    QMutexLocker lock(&d->mutex);
    d->wantPublish = publish; d->wantAudio = a; d->wantVideo = v;
    if (!publish || !a) { d->pendingCapture.clear(); d->capture.reset(); }
    if (d->context) d->media(d->context, publish, a, v);
}
void RtcSession::setPlaybackEnabled(bool enabled) {
    d->playback = enabled;
    if (!enabled) d->speakers.clear();
}
void RtcSession::feedVideo(const QImage& input) {
    if (input.isNull()) return;
    QMutexLocker lock(&d->mutex);
    if (!d->context || !d->wantPublish || !d->wantVideo) return;
    QImage image = input;
    if (image.width() > 1280 || image.height() > 720) image = image.scaled(1280, 720, Qt::KeepAspectRatio, Qt::FastTransformation);
    image = image.convertToFormat(QImage::Format_RGBA8888);
    d->video(d->context, image.constBits(), image.width(), image.height(), image.bytesPerLine(), d->clock.nsecsElapsed() / 1000);
}
void RtcSession::feedAudio(const QByteArray& pcm) {
    QMutexLocker lock(&d->mutex);
    if (!d->context || !d->wantPublish || !d->wantAudio) return;
    d->pendingCapture += d->capture.convert(pcm, 44100, 1, 48000);
    while (d->pendingCapture.size() >= 960) {
        d->audio(d->context, reinterpret_cast<const int16_t*>(d->pendingCapture.constData()), 480);
        d->pendingCapture.remove(0, 960);
    }
}
void RtcSession::drain() {
    if (!d->inbox) return;
    auto inbox = d->inbox;
    QHash<QString, QImage> images;
    QHash<QString, std::deque<Audio>> audio;
    std::deque<std::pair<int, QString>> states;
    QStringList removed;
    {
        QMutexLocker lock(&inbox->mutex);
        images.swap(inbox->images); audio.swap(inbox->audio); states.swap(inbox->states); removed.swap(inbox->removed);
    }
    for (auto it = images.cbegin(); it != images.cend(); ++it) emit videoFrameReady(it.key(), it.value());
    for (const auto& id : removed) { d->speakers.erase(id); emit participantRemoved(id); }
    for (auto it = audio.cbegin(); it != audio.cend(); ++it) {
        auto& speaker = d->speakers[it.key()];
        if (!speaker) speaker = std::make_unique<Speaker>();
        for (const auto& frame : it.value()) {
            const auto record = speaker->record.convert(frame.bytes, frame.rate, frame.channels, 44100);
            if (!record.isEmpty()) emit audioPcmReady(it.key(), record);
            if (!d->playback) continue;
            if (!speaker->sink || speaker->rate != frame.rate || speaker->channels != frame.channels) {
                speaker->sink.reset(); speaker->io = nullptr; speaker->pending.clear();
                QAudioFormat format; format.setSampleRate(frame.rate); format.setChannelCount(frame.channels);
                format.setSampleFormat(QAudioFormat::Int16);
                const auto device = QMediaDevices::defaultAudioOutput();
                if (device.isNull() || !device.isFormatSupported(format)) continue;
                speaker->sink = std::make_unique<QAudioSink>(device, format);
                speaker->sink->setBufferSize(frame.rate * frame.channels * 2 / 10);
                speaker->io = speaker->sink->start(); speaker->rate = frame.rate; speaker->channels = frame.channels;
            }
            speaker->pending += frame.bytes;
            const qsizetype limit = frame.rate * frame.channels * 2 / 5;
            if (speaker->pending.size() > limit) speaker->pending.remove(0, speaker->pending.size() - limit);
        }
        if (speaker->io && !speaker->pending.isEmpty()) {
            const auto n = speaker->io->write(speaker->pending.constData(), qMin<qint64>(speaker->pending.size(), speaker->sink->bytesFree()));
            if (n > 0) speaker->pending.remove(0, n);
        }
    }
    for (const auto& item : states) {
        if (item.first == SMRTC_CONNECTED) emit connected();
        else if (item.first == SMRTC_PUBLISHING) emit publishingChanged(true);
        else if (item.first == SMRTC_STOPPED_PUBLISHING) emit publishingChanged(false);
        else if (item.first == SMRTC_ERROR) emit errorOccurred(item.second);
        else if (item.first == SMRTC_CLOSED) { leave(); emit publishingChanged(false); emit closed(); }
    }
}
