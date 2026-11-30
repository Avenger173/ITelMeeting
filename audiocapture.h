#ifndef AUDIOCAPTURE_H
#define AUDIOCAPTURE_H

#include <QObject>
#include <QThread>
#include <QMutex>
#include <QFile>
#include <QString>
#include <QByteArray>
#include <atomic>
#include <QAudioSink>
#include <QElapsedTimer>

#include "audiodenoiser.h"

extern "C" {
#include <libavdevice/avdevice.h>
#include <libavformat/avformat.h>
#include <libavutil/opt.h>
#include <libswresample/swresample.h>
#include <libavcodec/avcodec.h>
}

class AudioCapture : public QObject
{
    Q_OBJECT
public:
    explicit AudioCapture(QObject *parent = nullptr);
    ~AudioCapture();

    bool startCapture(const QString &deviceName, bool saveAudio, bool playAudio, QAudioFormat outputFormat);
    void stop();
    void cleanup();
    void setDenoiseConfig(bool enabled, const QString &modeName);

signals:
    void logMessage(const QString &msg);
    void audioFrameReady(QByteArray data);

public slots:
    void captureLoop();

private:
    static int interruptCallback(void *opaque);

    std::atomic_bool running;
    QMutex mutex;
    QAudioSink *audioSink = nullptr;

    AVFormatContext *fmtCtx = nullptr;
    AVCodecContext *codecCtx = nullptr;
    SwrContext *swrCtx = nullptr;
    int audioStreamIndex = -1;

    QFile outFile;
    bool enableSave = false;
    bool enablePlay = false;
    qint64 totalAudioBytes = 0;

    bool denoiseEnabled = false;
    QString denoiseMode = QStringLiteral("off");
    AudioDenoiser audioDenoiser;
};

#endif // AUDIOCAPTURE_H
