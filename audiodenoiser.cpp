#include "audiodenoiser.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

extern "C" {
#include <libswresample/swresample.h>
#include <libavutil/channel_layout.h>
#include <libavutil/mathematics.h>
#include <libavutil/samplefmt.h>
#include <libavutil/mem.h>
#include "rnnoise.h"
}

namespace {

constexpr int kRnnoiseSampleRate = 48000;
constexpr int kRnnoiseFrameSize = 480;

static float computeHighPassAlpha(int sampleRate, float cutoffHz)
{
    const float sr = std::max(8000.0f, static_cast<float>(sampleRate));
    const float dt = 1.0f / sr;
    const float rc = 1.0f / (2.0f * 3.1415926535f * std::max(20.0f, cutoffHz));
    return rc / (rc + dt);
}

}

AudioDenoiser::AudioDenoiser()
{
    resetLegacyState();
    updateMixForMode();
}

AudioDenoiser::~AudioDenoiser()
{
    destroyRnnoiseRuntime();
}

AudioDenoiser::Mode AudioDenoiser::parseMode(bool enabled, const QString &modeName)
{
    if (!enabled) return Mode::Off;

    const QString normalized = modeName.trimmed().toLower();
    if (normalized == QStringLiteral("strong")) {
        return Mode::Strong;
    }
    if (normalized == QStringLiteral("standard")) {
        return Mode::Standard;
    }
    return Mode::Off;
}

void AudioDenoiser::resetLegacyState()
{
    hpAlpha_ = computeHighPassAlpha(sampleRate_, 120.0f);
    prevIn_ = 0.0f;
    prevOut_ = 0.0f;
    noiseRms_ = 0.0f;
    gateGain_ = 1.0f;
    warmupFrames_ = 0;
}

void AudioDenoiser::destroyRnnoiseRuntime()
{
    rnnoiseReady_ = false;

    if (rnnoiseState_) {
        rnnoise_destroy(rnnoiseState_);
        rnnoiseState_ = nullptr;
    }
    if (swrTo48k_) {
        swr_free(&swrTo48k_);
    }
    if (swrFrom48k_) {
        swr_free(&swrFrom48k_);
    }

    temp48kIn_.clear();
    temp48kOut_.clear();
    tempOut_.clear();
    rnnoiseIn_.clear();
    rnnoiseOut_.clear();
}

void AudioDenoiser::updateMixForMode()
{
    switch (mode_) {
    case Mode::Standard:
        dryMix_ = 0.22f;
        break;
    case Mode::Strong:
        dryMix_ = 0.04f;
        break;
    case Mode::Off:
    default:
        dryMix_ = 0.0f;
        break;
    }
}

bool AudioDenoiser::prepareRnnoiseRuntime()
{
    destroyRnnoiseRuntime();
    if (mode_ == Mode::Off) return false;

    rnnoiseState_ = rnnoise_create(nullptr);
    if (!rnnoiseState_) {
        return false;
    }

    AVChannelLayout monoLayout;
    av_channel_layout_default(&monoLayout, 1);

    swrTo48k_ = swr_alloc();
    swrFrom48k_ = swr_alloc();
    if (!swrTo48k_ || !swrFrom48k_) {
        av_channel_layout_uninit(&monoLayout);
        destroyRnnoiseRuntime();
        return false;
    }

    if (swr_alloc_set_opts2(&swrTo48k_,
                            &monoLayout, AV_SAMPLE_FMT_S16, kRnnoiseSampleRate,
                            &monoLayout, AV_SAMPLE_FMT_S16, sampleRate_,
                            0, nullptr) < 0
        || swr_alloc_set_opts2(&swrFrom48k_,
                               &monoLayout, AV_SAMPLE_FMT_S16, sampleRate_,
                               &monoLayout, AV_SAMPLE_FMT_S16, kRnnoiseSampleRate,
                               0, nullptr) < 0) {
        av_channel_layout_uninit(&monoLayout);
        destroyRnnoiseRuntime();
        return false;
    }
    av_channel_layout_uninit(&monoLayout);

    if (swr_init(swrTo48k_) < 0 || swr_init(swrFrom48k_) < 0) {
        destroyRnnoiseRuntime();
        return false;
    }

    temp48kIn_.resize(kRnnoiseFrameSize + 8);
    temp48kOut_.resize(kRnnoiseFrameSize);
    tempOut_.resize(std::max(1, inputFrameSamples_) + 8);
    rnnoiseIn_.resize(kRnnoiseFrameSize);
    rnnoiseOut_.resize(kRnnoiseFrameSize);

    rnnoiseReady_ = true;
    return true;
}

void AudioDenoiser::setMode(Mode mode, int sampleRate)
{
    const int normalizedRate = std::max(8000, sampleRate);
    const bool changed = (mode_ != mode) || (sampleRate_ != normalizedRate);
    if (!changed) return;

    mode_ = mode;
    sampleRate_ = normalizedRate;
    inputFrameSamples_ = std::max(1, static_cast<int>(
                                      av_rescale_rnd(kRnnoiseFrameSize, sampleRate_, kRnnoiseSampleRate, AV_ROUND_DOWN)));

    resetLegacyState();
    updateMixForMode();

    if (mode_ != Mode::Off) {
        prepareRnnoiseRuntime();
    } else {
        destroyRnnoiseRuntime();
    }
}

void AudioDenoiser::configure(bool enabled, const QString &modeName, int sampleRate)
{
    setMode(parseMode(enabled, modeName), sampleRate);
}

void AudioDenoiser::reset(int sampleRate)
{
    sampleRate_ = std::max(8000, sampleRate);
    inputFrameSamples_ = std::max(1, static_cast<int>(
                                      av_rescale_rnd(kRnnoiseFrameSize, sampleRate_, kRnnoiseSampleRate, AV_ROUND_DOWN)));
    resetLegacyState();
    if (mode_ != Mode::Off) {
        prepareRnnoiseRuntime();
    }
}

int AudioDenoiser::preferredInputFrameSamples() const
{
    return (mode_ == Mode::Off) ? 1024 : inputFrameSamples_;
}

bool AudioDenoiser::processRnnoise(QByteArray &pcm)
{
    if (!rnnoiseReady_ || !rnnoiseState_ || pcm.size() < 4) return false;

    auto *samples = reinterpret_cast<int16_t *>(pcm.data());
    const int sampleCount = pcm.size() / static_cast<int>(sizeof(int16_t));
    if (sampleCount != inputFrameSamples_) return false;

    const uint8_t *inData[1] = {reinterpret_cast<const uint8_t *>(samples)};
    uint8_t *to48kData[1] = {reinterpret_cast<uint8_t *>(temp48kIn_.data())};
    const int produced48k = swr_convert(swrTo48k_, to48kData, static_cast<int>(temp48kIn_.size()), inData, sampleCount);
    if (produced48k != kRnnoiseFrameSize) {
        return false;
    }

    for (int i = 0; i < kRnnoiseFrameSize; ++i) {
        rnnoiseIn_[i] = static_cast<float>(temp48kIn_[i]);
    }
    rnnoise_process_frame(rnnoiseState_, rnnoiseOut_.data(), rnnoiseIn_.data());

    for (int i = 0; i < kRnnoiseFrameSize; ++i) {
        const float wet = rnnoiseOut_[i];
        const float dry = rnnoiseIn_[i];
        const float mixed = dry * dryMix_ + wet * (1.0f - dryMix_);
        temp48kOut_[i] = static_cast<int16_t>(std::lround(std::clamp(mixed, -32768.0f, 32767.0f)));
    }

    const uint8_t *from48kData[1] = {reinterpret_cast<const uint8_t *>(temp48kOut_.data())};
    uint8_t *outData[1] = {reinterpret_cast<uint8_t *>(tempOut_.data())};
    const int producedOut = swr_convert(swrFrom48k_, outData, static_cast<int>(tempOut_.size()), from48kData, kRnnoiseFrameSize);
    if (producedOut != sampleCount) {
        return false;
    }

    std::copy(tempOut_.begin(), tempOut_.begin() + sampleCount, samples);
    return true;
}

void AudioDenoiser::processLegacy(QByteArray &pcm)
{
    if (mode_ == Mode::Off || pcm.size() < 4) return;

    auto *samples = reinterpret_cast<int16_t *>(pcm.data());
    const int sampleCount = pcm.size() / static_cast<int>(sizeof(int16_t));
    if (sampleCount <= 0) return;

    std::vector<float> filtered(sampleCount);
    float sumSq = 0.0f;
    for (int i = 0; i < sampleCount; ++i) {
        const float x = static_cast<float>(samples[i]) / 32768.0f;
        const float y = hpAlpha_ * (prevOut_ + x - prevIn_);
        prevIn_ = x;
        prevOut_ = y;
        filtered[i] = y;
        sumSq += y * y;
    }

    const float rms = std::sqrt(sumSq / std::max(1, sampleCount) + 1.0e-9f);
    if (warmupFrames_ == 0) {
        noiseRms_ = rms;
    } else if (warmupFrames_ < 30) {
        noiseRms_ = noiseRms_ * 0.88f + rms * 0.12f;
    } else if (rms < noiseRms_ * 1.8f) {
        noiseRms_ = noiseRms_ * 0.985f + rms * 0.015f;
    } else {
        noiseRms_ = noiseRms_ * 0.999f + rms * 0.001f;
    }
    ++warmupFrames_;
    noiseRms_ = std::clamp(noiseRms_, 0.0005f, 0.08f);

    float threshold = 0.007f;
    float minGain = 0.45f;
    float curve = 1.15f;
    float attack = 0.30f;
    float release = 0.10f;

    if (mode_ == Mode::Strong) {
        threshold = std::max(0.009f, noiseRms_ * 3.2f);
        minGain = 0.28f;
        curve = 1.35f;
        attack = 0.35f;
        release = 0.08f;
    } else {
        threshold = std::max(0.007f, noiseRms_ * 2.4f);
    }

    const float ratio = std::clamp(rms / std::max(threshold, 1.0e-6f), 0.0f, 1.0f);
    const float targetGain = (rms >= threshold)
                                 ? 1.0f
                                 : (minGain + (1.0f - minGain) * std::pow(ratio, curve));
    const float smooth = (targetGain > gateGain_) ? attack : release;
    const float nextGain = gateGain_ + smooth * (targetGain - gateGain_);

    for (int i = 0; i < sampleCount; ++i) {
        const float t = static_cast<float>(i + 1) / static_cast<float>(sampleCount);
        const float gain = gateGain_ + (nextGain - gateGain_) * t;
        const float out = std::clamp(filtered[i] * gain, -0.999f, 0.999f);
        samples[i] = static_cast<int16_t>(std::lround(out * 32767.0f));
    }

    gateGain_ = nextGain;
}

void AudioDenoiser::process(QByteArray &pcm)
{
    if (mode_ == Mode::Off || pcm.size() < 4) return;

    if (processRnnoise(pcm)) {
        return;
    }

    processLegacy(pcm);
}
