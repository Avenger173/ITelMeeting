#pragma once
#include <QObject>
#include <QImage>
#include <memory>

// Qt-facing media transport. SDK headers/STL never cross the native DLL ABI.
// join/leave/setMedia run on the object's thread. feed methods are thread safe.
class RtcSession final : public QObject {
    Q_OBJECT
public:
    explicit RtcSession(QObject *parent = nullptr);
    ~RtcSession() override;
    bool join(const QString& url, const QString& token);
    void leave();
    bool isActive() const;
    void setMedia(bool publishing, bool audioEnabled, bool videoEnabled);
    void setPlaybackEnabled(bool enabled);
    void feedVideo(const QImage& image);
    void feedAudio(const QByteArray& monoS16At44100);
signals:
    void connected();
    void publishingChanged(bool publishing);
    void closed();
    void errorOccurred(const QString& message);
    void videoFrameReady(const QString& identity, const QImage& image);
    // Mono S16 at 44.1 kHz, matching the existing recorder input.
    void audioPcmReady(const QString& identity, const QByteArray& pcm);
    void participantRemoved(const QString& identity);
private:
    struct Impl;
    std::unique_ptr<Impl> d;
    void drain();
    void beginJoin(const QString& url, const QString& token, quint64 generation);
};
