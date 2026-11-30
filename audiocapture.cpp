#include "audiocapture.h"

#include <QDateTime>
#include <QDebug>
#include <QMediaDevices>

#pragma pack(push, 1)
struct WAVHeader {
    char riff[4] = {'R', 'I', 'F', 'F'};
    uint32_t fileSize = 0;
    char wave[4] = {'W', 'A', 'V', 'E'};
    char fmt[4] = {'f', 'm', 't', ' '};
    uint32_t fmtSize = 16;
    uint16_t audioFormat = 1;
    uint16_t numChannels = 1;
    uint32_t sampleRate = 44100;
    uint32_t byteRate = 44100 * 2;
    uint16_t blockAlign = 2;
    uint16_t bitsPerSample = 16;
    char data[4] = {'d', 'a', 't', 'a'};
    uint32_t dataSize = 0;
};
#pragma pack(pop)

AudioCapture::AudioCapture(QObject *parent)
    : QObject(parent)
{
}

AudioCapture::~AudioCapture()
{
    cleanup();
}

bool AudioCapture::startCapture(const QString &deviceName, bool saveAudio, bool playAudio, QAudioFormat outputFormat)
{
    Q_UNUSED(outputFormat);

    running = true;
    enableSave = saveAudio;
    enablePlay = playAudio;

    avdevice_register_all();
    const AVInputFormat *inputFormat = av_find_input_format("dshow");
    AVDictionary *options = nullptr;
    av_dict_set(&options, "sample_rate", "44100", 0);
    av_dict_set(&options, "channels", "1", 0);
    av_dict_set(&options, "audio_buffer_size", "20", 0);
    av_dict_set(&options, "rtbufsize", "8M", 0);
    av_dict_set(&options, "thread_queue_size", "64", 0);

    fmtCtx = avformat_alloc_context();
    if (!fmtCtx) {
        emit logMessage(QStringLiteral("创建 AVFormatContext 失败"));
        av_dict_free(&options);
        return false;
    }

    fmtCtx->interrupt_callback.callback = &AudioCapture::interruptCallback;
    fmtCtx->interrupt_callback.opaque = this;

    if (avformat_open_input(&fmtCtx, deviceName.toStdString().c_str(), inputFormat, &options) < 0) {
        emit logMessage(QStringLiteral("无法打开音频设备"));
        av_dict_free(&options);
        cleanup();
        return false;
    }
    av_dict_free(&options);

    if (avformat_find_stream_info(fmtCtx, nullptr) < 0) {
        emit logMessage(QStringLiteral("无法获取音频流信息"));
        cleanup();
        return false;
    }

    for (unsigned int i = 0; i < fmtCtx->nb_streams; ++i) {
        if (fmtCtx->streams[i]->codecpar->codec_type == AVMEDIA_TYPE_AUDIO) {
            audioStreamIndex = static_cast<int>(i);
            break;
        }
    }

    if (audioStreamIndex == -1) {
        emit logMessage(QStringLiteral("未找到音频流"));
        cleanup();
        return false;
    }

    const AVCodec *codec = avcodec_find_decoder(fmtCtx->streams[audioStreamIndex]->codecpar->codec_id);
    codecCtx = avcodec_alloc_context3(codec);
    if (!codecCtx) {
        emit logMessage(QStringLiteral("创建音频解码器上下文失败"));
        cleanup();
        return false;
    }

    avcodec_parameters_to_context(codecCtx, fmtCtx->streams[audioStreamIndex]->codecpar);
    if (codecCtx->ch_layout.nb_channels == 0) {
        int channels = fmtCtx->streams[audioStreamIndex]->codecpar->ch_layout.nb_channels;
        if (channels == 0) channels = 1;
        av_channel_layout_default(&codecCtx->ch_layout, channels);
    }

    if (avcodec_open2(codecCtx, codec, nullptr) < 0) {
        emit logMessage(QStringLiteral("音频解码器打开失败"));
        cleanup();
        return false;
    }

    AVChannelLayout outLayout;
    av_channel_layout_default(&outLayout, 1);

    swrCtx = swr_alloc();
    if (!swrCtx) {
        emit logMessage(QStringLiteral("创建 SwrContext 失败"));
        av_channel_layout_uninit(&outLayout);
        cleanup();
        return false;
    }

    if (swr_alloc_set_opts2(&swrCtx,
                            &outLayout, AV_SAMPLE_FMT_S16, 44100,
                            &codecCtx->ch_layout, codecCtx->sample_fmt, codecCtx->sample_rate,
                            0, nullptr) < 0) {
        emit logMessage(QStringLiteral("配置 SwrContext 失败"));
        av_channel_layout_uninit(&outLayout);
        cleanup();
        return false;
    }
    av_channel_layout_uninit(&outLayout);

    if (swr_init(swrCtx) < 0) {
        emit logMessage(QStringLiteral("初始化 SwrContext 失败"));
        cleanup();
        return false;
    }

    if (enableSave) {
        const QString filename = QDateTime::currentDateTime().toString("yyyyMMdd_hhmmss") + ".wav";
        outFile.setFileName(filename);
        if (!outFile.open(QIODevice::WriteOnly)) {
            emit logMessage(QStringLiteral("音频文件打开失败"));
            cleanup();
            return false;
        }

        WAVHeader header;
        outFile.write(reinterpret_cast<const char *>(&header), sizeof(WAVHeader));
        totalAudioBytes = 0;
        emit logMessage(QStringLiteral("保存音频到 %1").arg(filename));
    }

    return true;
}

void AudioCapture::setDenoiseConfig(bool enabled, const QString &modeName)
{
    QMutexLocker locker(&mutex);
    QString normalized = modeName.trimmed().toLower();
    if (!enabled) {
        normalized = QStringLiteral("off");
    }
    if (normalized != QStringLiteral("standard") && normalized != QStringLiteral("strong")) {
        normalized = QStringLiteral("off");
    }
    denoiseEnabled = (normalized != QStringLiteral("off"));
    denoiseMode = normalized;
}

void AudioCapture::captureLoop()
{
    AVPacket *pkt = av_packet_alloc();
    if (!pkt) {
        emit logMessage(QStringLiteral("无法分配 AVPacket"));
        return;
    }

    if (audioStreamIndex < 0) {
        emit logMessage(QStringLiteral("未找到音频流"));
        av_packet_free(&pkt);
        return;
    }

    emit logMessage(QStringLiteral("开始音频采集线程"));

    running = true;
    QByteArray denoisePendingBuffer;
    bool activeDenoiseEnabled = false;
    QString activeDenoiseMode = QStringLiteral("off");

    const auto dispatchAudioChunk = [this](const QByteArray &chunk) {
        if (chunk.isEmpty()) return;
        emit audioFrameReady(chunk);
        if (enableSave && outFile.isOpen()) {
            outFile.write(chunk);
            totalAudioBytes += chunk.size();
        }
    };

    while (running) {
        const int readRet = av_read_frame(fmtCtx, pkt);
        if (readRet < 0) {
            if (!running.load()) break;
            continue;
        }

        if (pkt->stream_index != audioStreamIndex) {
            av_packet_unref(pkt);
            continue;
        }

        int ret = avcodec_send_packet(codecCtx, pkt);
        if (ret < 0) {
            emit logMessage(QStringLiteral("发送音频数据失败"));
            av_packet_unref(pkt);
            continue;
        }

        AVFrame *frame = av_frame_alloc();
        ret = avcodec_receive_frame(codecCtx, frame);
        if (ret == 0) {
            uint8_t **convertedSamples = nullptr;
            const int maxSamples = frame->nb_samples;
            const int outBytesPerSample = av_get_bytes_per_sample(AV_SAMPLE_FMT_S16);

            av_samples_alloc_array_and_samples(
                &convertedSamples,
                nullptr,
                1,
                maxSamples,
                AV_SAMPLE_FMT_S16,
                0);

            const int convertedCount = swr_convert(
                swrCtx,
                convertedSamples,
                maxSamples,
                (const uint8_t **)frame->data,
                frame->nb_samples);

            if (convertedCount > 0) {
                const int outBytes = convertedCount * outBytesPerSample;
                QByteArray outBuffer(reinterpret_cast<const char *>(convertedSamples[0]), outBytes);

                bool denoiseOn = false;
                QString denoiseModeSnapshot;
                {
                    QMutexLocker locker(&mutex);
                    denoiseOn = denoiseEnabled;
                    denoiseModeSnapshot = denoiseMode;
                }

                if (activeDenoiseEnabled != denoiseOn || activeDenoiseMode != denoiseModeSnapshot) {
                    denoisePendingBuffer.clear();
                    activeDenoiseEnabled = denoiseOn;
                    activeDenoiseMode = denoiseModeSnapshot;
                    audioDenoiser.configure(denoiseOn, denoiseModeSnapshot, 44100);
                    audioDenoiser.reset(44100);
                    audioDenoiser.configure(denoiseOn, denoiseModeSnapshot, 44100);
                } else {
                    audioDenoiser.configure(denoiseOn, denoiseModeSnapshot, 44100);
                }

                if (denoiseOn) {
                    // RNNoise 以 48k/480 样本帧处理；44.1k 路径下用 441 样本块精确对齐。
                    const int rnnoiseChunkBytes = std::max(1, audioDenoiser.preferredInputFrameSamples()) * 2;
                    denoisePendingBuffer.append(outBuffer);

                    while (denoisePendingBuffer.size() >= rnnoiseChunkBytes) {
                        QByteArray chunk(denoisePendingBuffer.constData(), rnnoiseChunkBytes);
                        denoisePendingBuffer.remove(0, rnnoiseChunkBytes);
                        audioDenoiser.process(chunk);
                        dispatchAudioChunk(chunk);
                    }
                } else {
                    denoisePendingBuffer.clear();
                    const int chunkSamples = 1024;
                    const int chunkBytes = chunkSamples * 2;
                    int offset = 0;
                    while (offset < outBytes) {
                        const int n = qMin(chunkBytes, outBytes - offset);
                        QByteArray chunk(outBuffer.constData() + offset, n);
                        dispatchAudioChunk(chunk);
                        offset += n;
                    }
                }
            }

            if (convertedSamples) {
                av_freep(&convertedSamples[0]);
                av_freep(&convertedSamples);
            }
            av_frame_free(&frame);
        } else {
            av_frame_free(&frame);
        }

        av_packet_unref(pkt);
    }

    av_packet_free(&pkt);
    emit logMessage(QStringLiteral("音频采集线程已退出"));
}

int AudioCapture::interruptCallback(void *opaque)
{
    auto *self = static_cast<AudioCapture *>(opaque);
    if (!self) return 0;
    return self->running.load() ? 0 : 1;
}

void AudioCapture::stop()
{
    running = false;
    qDebug() << "[AudioCapture] stop requested";
}

void AudioCapture::cleanup()
{
    if (outFile.isOpen()) {
        WAVHeader header;
        header.dataSize = static_cast<uint32_t>(totalAudioBytes);
        header.fileSize = header.dataSize + sizeof(WAVHeader) - 8;
        outFile.seek(0);
        outFile.write(reinterpret_cast<const char *>(&header), sizeof(WAVHeader));
        outFile.close();
    }

    if (codecCtx) {
        avcodec_free_context(&codecCtx);
        codecCtx = nullptr;
    }
    if (fmtCtx) {
        avformat_close_input(&fmtCtx);
        fmtCtx = nullptr;
    }
    if (swrCtx) {
        swr_free(&swrCtx);
    }

    qDebug() << "[AudioCapture] cleanup done";
}
