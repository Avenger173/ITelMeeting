#include "../../videocapture.h"
#include <QApplication>
#include <QWidget>
#include <QTimer>
#include <QDebug>

int main(int argc, char** argv)
{
    QApplication application(argc, argv);
    application.setQuitOnLastWindowClosed(false);
    QWidget pattern;
    pattern.setWindowTitle("SmartMeet capture source test");
    pattern.resize(320,240);
    pattern.setStyleSheet("background:rgb(230,40,30)");
    pattern.show();
    QThread captureThread;
    auto* capture = new VideoCapture;
    if (!capture->open(0)) { delete capture; qCritical() << "Camera unavailable"; return 2; }
    capture->moveToThread(&captureThread);
    QObject::connect(&captureThread,&QThread::started,capture,&VideoCapture::captureLoop);
    QObject::connect(&captureThread,&QThread::finished,capture,&QObject::deleteLater);
    int frames=0, phase=0, previousFrames=0;
    QImage latest;
    quint64 expectedRevision=capture->setCaptureMode(0);
    QObject::connect(capture,&VideoCapture::frameCaptured,&application,[&](const QImage& frame){ ++frames; latest=frame; });
    QObject::connect(capture,&VideoCapture::captureSourceApplied,&application,[&](int mode,quint64 revision){
        if (revision != expectedRevision) return;
        if (frames<=previousFrames || latest.isNull() || mode!=(phase==1?1:0)) { application.exit(3); return; }
        qInfo() << "Source applied after frame: phase / mode / frames:" << phase << mode << frames;
        previousFrames=frames;
        if (phase==0) {
            phase=1;
            capture->setShareTarget(0,quint64(pattern.winId()));
            expectedRevision=capture->setCaptureMode(1);
        } else if (phase==1) {
            const auto color=latest.pixelColor(latest.width()/2,latest.height()/2);
            if (color.red()<150 || color.blue()>100) { application.exit(4); return; }
            phase=2;
            expectedRevision=capture->setCaptureMode(0);
        } else {
            application.exit(0);
        }
    });
    QTimer::singleShot(20000,&application,[&]{ application.exit(5); });
    captureThread.start();
    const int result=application.exec();
    capture->stop();
    captureThread.quit();
    captureThread.wait();
    qInfo() << "Camera -> generated window -> camera:" << (result==0);
    return result;
}
