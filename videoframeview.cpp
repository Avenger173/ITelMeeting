#include "videoframeview.h"
#include "apppaths.h"
#include <QGuiApplication>
#include <QOffscreenSurface>
#include <QOpenGLContext>
#include <QOpenGLFunctions>
#include <QOpenGLShaderProgram>
#include <QOpenGLWidget>
#include <QPainter>
#include <QResizeEvent>
#include <QSettings>
#include <QThread>
#include <QTimer>
#include <memory>
#include <functional>
#include <cmath>

namespace {
bool graphicsAvailable() {
    static const bool available = [] {
        if (QGuiApplication::platformName() == "offscreen" || QGuiApplication::platformName() == "minimal") return false;
        QSurfaceFormat format; format.setVersion(2,1); format.setProfile(QSurfaceFormat::NoProfile);
        QOpenGLContext context; context.setFormat(format);
        if (!context.create() || context.isOpenGLES() || context.format().profile() == QSurfaceFormat::CoreProfile) return false;
        QOffscreenSurface surface; surface.setFormat(context.format()); surface.create();
        auto* previous = QOpenGLContext::currentContext();
        auto* previousSurface = previous ? previous->surface() : nullptr;
        if (!surface.isValid() || !context.makeCurrent(&surface)) return false;
        auto* functions = context.functions(); functions->initializeOpenGLFunctions();
        const auto* name = functions->glGetString(GL_RENDERER);
        const QString renderer = name ? QString::fromLatin1(reinterpret_cast<const char*>(name)) : QString();
        bool hardware = !renderer.isEmpty();
        for (const QString& software : {QStringLiteral("llvmpipe"),QStringLiteral("softpipe"),QStringLiteral("GDI Generic"),QStringLiteral("SwiftShader")})
            if (renderer.contains(software,Qt::CaseInsensitive)) hardware = false;
        context.doneCurrent();
        if (previous && previousSurface) previous->makeCurrent(previousSurface);
        return hardware;
    }();
    return available;
}

VideoFrameView::Backend configuredBackend() {
    QSettings configuration(AppPaths::configFile(),QSettings::IniFormat);
    const QString overrideValue = qEnvironmentVariable("SMARTMEET_PREVIEW_BACKEND").trimmed();
    const QString backend = overrideValue.isEmpty() ? configuration.value("rendering/preview_backend","auto").toString().trimmed() : overrideValue;
    return backend.compare("raster",Qt::CaseInsensitive)==0 ? VideoFrameView::Backend::Raster : VideoFrameView::Backend::Auto;
}

void paintOverlays(QPainter& painter, const QRectF& area, const QVector<VideoOverlay>& overlays) {
    if (area.isEmpty()) return;
    painter.save(); painter.setClipRect(area); painter.setRenderHint(QPainter::Antialiasing);
    QFont font = painter.font(); font.setPointSize(9); font.setBold(true); painter.setFont(font);
    const QColor blue("#58c4ff");
    QRectF reservedBadge;
    for (const auto& annotation : overlays) if(annotation.badgeOnly) {
        reservedBadge=QRectF(area.topLeft()+QPointF(6,6),painter.fontMetrics().size(Qt::TextSingleLine,annotation.text)+QSize(12,6)).intersected(area);
        break;
    }
    for (const auto& annotation : overlays) {
        if (annotation.badgeOnly) {
            const QSizeF textSize=painter.fontMetrics().size(Qt::TextSingleLine,annotation.text)+QSize(12,6);
            const QRectF badge=QRectF(area.topLeft()+QPointF(6,6),textSize).intersected(area);
            painter.fillRect(badge,QColor(12,20,34,230));painter.setPen(blue);
            painter.drawText(badge.adjusted(6,0,-3,0),Qt::AlignVCenter|Qt::AlignLeft,annotation.text);
            continue;
        }
        if (!std::isfinite(annotation.bounds.x()) || !std::isfinite(annotation.bounds.y()) || !std::isfinite(annotation.bounds.width()) || !std::isfinite(annotation.bounds.height())) continue;
        const QRectF normalized = annotation.bounds.normalized().intersected(QRectF(0,0,1,1));
        if (normalized.isEmpty()) continue;
        const QRectF box(area.left()+normalized.x()*area.width(),area.top()+normalized.y()*area.height(),normalized.width()*area.width(),normalized.height()*area.height());
        painter.setPen(QPen(blue,2)); painter.setBrush(Qt::NoBrush); painter.drawRoundedRect(box,5,5);
        if (annotation.text.isEmpty()) continue;
        const QSizeF textSize = painter.fontMetrics().size(Qt::TextSingleLine,annotation.text)+QSize(12,6);
        QRectF badge(QPointF(box.left(),qMax(area.top(),box.top()-textSize.height()-3)),textSize);
        if(badge.intersects(reservedBadge))badge.moveTop(qMin(qMax(box.top()+3,reservedBadge.bottom()+3),area.bottom()-badge.height()));
        badge = badge.intersected(area);
        painter.fillRect(badge,QColor(12,20,34,230)); painter.setPen(blue);
        painter.drawText(badge.adjusted(6,0,-3,0),Qt::AlignVCenter|Qt::AlignLeft,annotation.text);
    }
    painter.restore();
}
}

class VideoTextureCanvas : public QOpenGLWidget {
public:
    explicit VideoTextureCanvas(QWidget* parent) : QOpenGLWidget(parent) {
        setObjectName("videoTextureCanvas"); setAttribute(Qt::WA_TransparentForMouseEvents);
        setFocusPolicy(Qt::NoFocus);
        QSurfaceFormat format; format.setVersion(2,1); format.setProfile(QSurfaceFormat::NoProfile); setFormat(format);
    }
    ~VideoTextureCanvas() override { QObject::disconnect(contextConnection); cleanup(); }
    QImage image;
    QVector<VideoOverlay> overlays;
    QString placeholder;
    std::function<void()> failed;
    quint64 uploads = 0;
    bool usable = false;
protected:
    void initializeGL() override {
        QObject::disconnect(contextConnection);
        contextConnection = connect(context(),&QOpenGLContext::aboutToBeDestroyed,this,&VideoTextureCanvas::cleanup,Qt::DirectConnection);
        auto* functions = context()->functions(); functions->initializeOpenGLFunctions();
        program = std::make_unique<QOpenGLShaderProgram>();
        const char* vertex = "#version 120\nattribute vec2 position; attribute vec2 uv; varying vec2 coordinate; void main(){gl_Position=vec4(position,0.0,1.0);coordinate=uv;}";
        const char* fragment = "#version 120\nuniform sampler2D sourceTexture; varying vec2 coordinate; void main(){vec4 value=texture2D(sourceTexture,coordinate);gl_FragColor=vec4(value.rgb*value.a,1.0);}";
        if (!program->addShaderFromSourceCode(QOpenGLShader::Vertex,vertex) || !program->addShaderFromSourceCode(QOpenGLShader::Fragment,fragment) || !program->link()) { fallback(); return; }
        functions->glGenTextures(1,&texture); functions->glBindTexture(GL_TEXTURE_2D,texture);
        functions->glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_LINEAR);
        functions->glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,GL_LINEAR);
        functions->glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE);
        functions->glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
        functions->glGetIntegerv(GL_MAX_TEXTURE_SIZE,&maximumSize);
        usable = texture != 0; uploadedKey = 0; textureSize = {};
        if (!usable) fallback();
    }
    void paintGL() override {
        QPainter painter(this);
        painter.beginNativePainting();
        auto* functions = context()->functions();
        functions->glDisable(GL_SCISSOR_TEST); functions->glDisable(GL_DEPTH_TEST); functions->glDisable(GL_CULL_FACE); functions->glDisable(GL_BLEND);
        functions->glViewport(0,0,qRound(width()*devicePixelRatioF()),qRound(height()*devicePixelRatioF()));
        functions->glClearColor(0,0,0,1); functions->glClear(GL_COLOR_BUFFER_BIT);
        const QRectF area = VideoFrameView::fittedRect(image.size(),size());
        if (usable && !image.isNull()) {
            if (image.width()>maximumSize || image.height()>maximumSize) { painter.endNativePainting(); fallback(); return; }
            functions->glActiveTexture(GL_TEXTURE0); functions->glBindTexture(GL_TEXTURE_2D,texture);
            if (uploadedKey != image.cacheKey()) {
                QImage pixels = image;
                if (pixels.format()!=QImage::Format_RGB888 && pixels.format()!=QImage::Format_RGBA8888) pixels=pixels.convertToFormat(QImage::Format_RGBA8888);
                const int channels = pixels.format()==QImage::Format_RGB888 ? 3 : 4;
                const GLenum format = channels==3 ? GL_RGB : GL_RGBA;
                if (textureSize != pixels.size()) {
                    functions->glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA,pixels.width(),pixels.height(),0,GL_RGBA,GL_UNSIGNED_BYTE,nullptr);
                    textureSize = pixels.size();
                }
                const qsizetype packed = qsizetype(pixels.width())*channels;
                const qsizetype aligned = (packed+3)&~qsizetype(3);
                if (pixels.bytesPerLine()==aligned || pixels.bytesPerLine()==packed) {
                    functions->glPixelStorei(GL_UNPACK_ALIGNMENT,pixels.bytesPerLine()==aligned ? 4 : 1);
                    functions->glTexSubImage2D(GL_TEXTURE_2D,0,0,0,pixels.width(),pixels.height(),format,GL_UNSIGNED_BYTE,pixels.constBits());
                } else {
                    functions->glPixelStorei(GL_UNPACK_ALIGNMENT,1);
                    for (int row=0;row<pixels.height();++row) functions->glTexSubImage2D(GL_TEXTURE_2D,0,0,row,pixels.width(),1,format,GL_UNSIGNED_BYTE,pixels.constScanLine(row));
                }
                functions->glPixelStorei(GL_UNPACK_ALIGNMENT,4);
                uploadedKey = image.cacheKey(); ++uploads;
            }
            const qreal density=devicePixelRatioF();
            functions->glViewport(qRound(area.x()*density),qRound((height()-area.bottom())*density),qRound(area.width()*density),qRound(area.height()*density));
            static const GLfloat vertices[] = {-1,1, 1,1, -1,-1, 1,-1};
            static const GLfloat coordinates[] = {0,0, 1,0, 0,1, 1,1};
            functions->glBindBuffer(GL_ARRAY_BUFFER,0);
            program->bind(); program->setUniformValue("sourceTexture",0);
            const int position=program->attributeLocation("position"), uv=program->attributeLocation("uv");
            program->enableAttributeArray(position);program->enableAttributeArray(uv);
            program->setAttributeArray(position,GL_FLOAT,vertices,2);program->setAttributeArray(uv,GL_FLOAT,coordinates,2);
            functions->glDrawArrays(GL_TRIANGLE_STRIP,0,4);
            program->disableAttributeArray(position);program->disableAttributeArray(uv);program->release();
            functions->glBindTexture(GL_TEXTURE_2D,0);
            if (functions->glGetError()!=GL_NO_ERROR) { painter.endNativePainting(); fallback(); return; }
        }
        painter.endNativePainting();
        if (image.isNull()) { painter.setPen(QColor("#9aa7bd")); painter.drawText(rect().adjusted(8,8,-8,-8),Qt::AlignCenter|Qt::TextWordWrap,placeholder); }
        else paintOverlays(painter,area,overlays);
    }
private:
    void fallback() { usable=false; if(failed)QTimer::singleShot(0,parent(),failed); }
    void cleanup() {
        usable=false;
        if (context() && context()->isValid()) {
            makeCurrent();
            if(texture)context()->functions()->glDeleteTextures(1,&texture);
            program.reset(); doneCurrent();
        } else program.reset();
        texture=0;textureSize={};uploadedKey=0;
    }
    GLuint texture=0;
    GLint maximumSize=0;
    qint64 uploadedKey=0;
    QSize textureSize;
    QMetaObject::Connection contextConnection;
    std::unique_ptr<QOpenGLShaderProgram> program;
};

VideoFrameView::VideoFrameView(QWidget* parent) : VideoFrameView(configuredBackend(),parent) {}
VideoFrameView::VideoFrameView(Backend backend,QWidget* parent) : QLabel(parent) {
    setAlignment(Qt::AlignCenter);
    if (backend==Backend::Auto && graphicsAvailable()) {
        canvas=new VideoTextureCanvas(this);canvas->setGeometry(rect());canvas->failed=[this]{useRaster();};
    }
}
VideoFrameView::~VideoFrameView() { delete canvas; }
QRectF VideoFrameView::fittedRect(const QSize& image,const QSize& viewport) {
    if (image.isEmpty() || viewport.isEmpty()) return {};
    const QSizeF scaled=QSizeF(image).scaled(QSizeF(viewport),Qt::KeepAspectRatio);
    return {QPointF((viewport.width()-scaled.width())*0.5,(viewport.height()-scaled.height())*0.5),scaled};
}
void VideoFrameView::setFrame(const QImage& image,const QVector<VideoOverlay>& overlays) {
    Q_ASSERT(thread()==QThread::currentThread());
    frame=image;annotations=overlays;QLabel::clear();
    if (canvas) { canvas->image=frame;canvas->overlays=annotations;canvas->placeholder.clear();canvas->update(); }
    else update();
}
void VideoFrameView::setText(const QString& text) {
    frame={};annotations.clear();QLabel::setText(text);
    if(canvas){canvas->image={};canvas->overlays.clear();canvas->placeholder=text;canvas->update();}
}
void VideoFrameView::clear() { setText({}); }
bool VideoFrameView::usingOpenGL() const { return canvas && canvas->usable && canvas->isValid(); }
quint64 VideoFrameView::textureUploads() const { return canvas ? canvas->uploads : 0; }
void VideoFrameView::useRaster() {
    if(!canvas)return;auto* previous=canvas;canvas=nullptr;previous->failed={};previous->hide();previous->deleteLater();update();
}
void VideoFrameView::resizeEvent(QResizeEvent* event) { QLabel::resizeEvent(event);if(canvas)canvas->setGeometry(rect()); }
void VideoFrameView::paintEvent(QPaintEvent* event) {
    if(canvas){QLabel::paintEvent(event);return;}
    if(frame.isNull()){QLabel::paintEvent(event);return;}
    QPainter painter(this);painter.fillRect(rect(),Qt::black);painter.setRenderHint(QPainter::SmoothPixmapTransform);
    const auto area=fittedRect(frame.size(),size());painter.drawImage(area,frame);paintOverlays(painter,area,annotations);
}
