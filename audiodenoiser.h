#ifndef AUDIODENOISER_H
#define AUDIODENOISER_H

#include <QByteArray>
#include <QString>
#include <cstdint>
#include <vector>

struct SwrContext;
struct DenoiseState;

class AudioDenoiser
{
public:
    enum class Mode {
        Off,
        Standard,
        Strong
    };

    AudioDenoiser();
    ~AudioDenoiser();

    void configure(bool enabled, const QString &modeName, int sampleRate);
    void reset(int sampleRate = 44100);
    void process(QByteArray &pcm);
    int preferredInputFrameSamples() const;

private:
    static Mode parseMode(bool enabled, const QString &modeName);
    void setMode(Mode mode, int sampleRate);
    void resetLegacyState();
    void destroyRnnoiseRuntime();
    bool prepareRnnoiseRuntime();
    bool processRnnoise(QByteArray &pcm);
    void processLegacy(QByteArray &pcm);
    void updateMixForMode();

    Mode mode_ = Mode::Off;
    int sampleRate_ = 44100;
    int inputFrameSamples_ = 441;
    float dryMix_ = 0.0f;
    bool rnnoiseReady_ = false;
    SwrContext *swrTo48k_ = nullptr;
    SwrContext *swrFrom48k_ = nullptr;
    DenoiseState *rnnoiseState_ = nullptr;
    std::vector<int16_t> temp48kIn_;
    std::vector<int16_t> temp48kOut_;
    std::vector<int16_t> tempOut_;
    std::vector<float> rnnoiseIn_;
    std::vector<float> rnnoiseOut_;
    float hpAlpha_ = 0.0f;
    float prevIn_ = 0.0f;
    float prevOut_ = 0.0f;
    float noiseRms_ = 0.0f;
    float gateGain_ = 1.0f;
    int warmupFrames_ = 0;
};

#endif // AUDIODENOISER_H
