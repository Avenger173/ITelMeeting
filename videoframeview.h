#pragma once
#include <QLabel>
#include <QImage>
#include <QRectF>
#include <QVector>

struct VideoOverlay {
    QRectF bounds;
    QString text;
    bool badgeOnly = false;
};
class VideoTextureCanvas;

class VideoFrameView : public QLabel {
    Q_OBJECT
public:
    enum class Backend { Auto, Raster };
    explicit VideoFrameView(QWidget* parent = nullptr);
    explicit VideoFrameView(Backend backend, QWidget* parent = nullptr);
    ~VideoFrameView() override;
    void setFrame(const QImage& image, const QVector<VideoOverlay>& overlays = {});
    void setText(const QString& text);
    void clear();
    bool usingOpenGL() const;
    quint64 textureUploads() const;
    QImage currentFrame() const { return frame; }
    QSize sizeHint() const override { return {320,180}; }
    static QRectF fittedRect(const QSize& image, const QSize& viewport);
protected:
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
private:
    void useRaster();
    QImage frame;
    QVector<VideoOverlay> annotations;
    VideoTextureCanvas* canvas = nullptr;
};
