#include "../../videoframeview.h"
#include <QtTest>
#include <QOpenGLWidget>
#include <QGridLayout>
#include <QSignalSpy>
#include <QScopeGuard>
#include <array>
#include <memory>

class RenderingChecks : public QObject {
    Q_OBJECT
    QImage quadrants() {
        QImage image(16,8,QImage::Format_RGB888);
        for(int row=0;row<image.height();++row)for(int column=0;column<image.width();++column)
            image.setPixelColor(column,row,row<4 ? (column<8 ? Qt::red : Qt::green) : (column<8 ? Qt::blue : Qt::yellow));
        return image;
    }
    QImage snapshot(VideoFrameView& view) {
        if(view.usingOpenGL())return view.findChild<QOpenGLWidget*>("videoTextureCanvas")->grabFramebuffer();
        return view.grab().toImage();
    }
    bool near(const QColor& actual,const QColor& expected,int tolerance=5) {
        return qAbs(actual.red()-expected.red())<=tolerance&&qAbs(actual.green()-expected.green())<=tolerance&&qAbs(actual.blue()-expected.blue())<=tolerance;
    }
private slots:
    void aspectAndEmptyBounds() {
        QCOMPARE(VideoFrameView::fittedRect({1920,1080},{400,400}),QRectF(0,87.5,400,225));
        QCOMPARE(VideoFrameView::fittedRect({100,200},{400,200}),QRectF(150,0,100,200));
        QVERIFY(VideoFrameView::fittedRect({},{400,400}).isEmpty());
    }
    void rasterKeepsSharedPixelsAndClearsPlaceholder() {
        VideoFrameView view(VideoFrameView::Backend::Raster);view.resize(320,240);view.show();
        const auto frame=quadrants();const auto key=frame.cacheKey();
        view.setFrame(frame);QTest::qWait(30);
        QVERIFY(!view.findChild<QOpenGLWidget*>());QCOMPARE(view.currentFrame().constBits(),frame.constBits());
        const auto result=snapshot(view);
        QVERIFY(near(result.pixelColor(result.width()/4,result.height()/3),Qt::red));
        QVERIFY(near(result.pixelColor(result.width()/4,2*result.height()/3),Qt::blue));
        QCOMPARE(frame.cacheKey(),key);
        view.setText(QStringLiteral("摄像头关闭"));QVERIFY(view.currentFrame().isNull());QCOMPARE(view.text(),QStringLiteral("摄像头关闭"));
        view.clear();QVERIFY(view.text().isEmpty());
    }
    void nativeGpuPreservesFormatsChannelsOrientationAndBars() {
        VideoFrameView view(VideoFrameView::Backend::Auto);view.resize(320,240);view.show();
        QVERIFY(QTest::qWaitForWindowExposed(&view));
        QTRY_VERIFY_WITH_TIMEOUT(view.usingOpenGL(),2000);
        for(auto format:{QImage::Format_RGB888,QImage::Format_RGBA8888,QImage::Format_ARGB32_Premultiplied}){
            const auto frame=quadrants().convertToFormat(format);view.setFrame(frame);
            const auto result=snapshot(view);
            QVERIFY(near(result.pixelColor(result.width()/4,result.height()/3),Qt::red));
            QVERIFY(near(result.pixelColor(3*result.width()/4,result.height()/3),Qt::green));
            QVERIFY(near(result.pixelColor(result.width()/4,2*result.height()/3),Qt::blue));
            QVERIFY(near(result.pixelColor(3*result.width()/4,2*result.height()/3),Qt::yellow));
            QVERIFY(near(result.pixelColor(2,2),Qt::black));
            QCOMPARE(view.currentFrame().constBits(),frame.constBits());
        }
        QVERIFY(snapshot(view).save(QCoreApplication::applicationDirPath()+"/render-quadrants.png"));
    }
    void paddedOddWidthAndArbitraryStride() {
        VideoFrameView view(VideoFrameView::Backend::Auto);view.resize(280,200);view.show();QVERIFY(QTest::qWaitForWindowExposed(&view));
        QTRY_VERIFY(view.usingOpenGL());
        for(int stride:{24,40}){
            QByteArray bytes(stride*5,char(0));QImage image(reinterpret_cast<uchar*>(bytes.data()),7,5,stride,QImage::Format_RGB888);
            image.fill(Qt::red);view.setFrame(image);const auto result=snapshot(view);
            QVERIFY(near(result.pixelColor(result.width()/2,result.height()/2),Qt::red));view.clear();
        }
    }
    void alphaFormatsCompositeAgainstBlack() {
        for(auto backend:{VideoFrameView::Backend::Raster,VideoFrameView::Backend::Auto}){
            VideoFrameView view(backend);view.resize(200,120);view.show();QVERIFY(QTest::qWaitForWindowExposed(&view));
            for(auto format:{QImage::Format_RGBA8888,QImage::Format_ARGB32_Premultiplied}){
                QImage image(16,8,format);image.fill(QColor(200,80,40,128));view.setFrame(image);
                const auto result=snapshot(view);QVERIFY(near(result.pixelColor(result.width()/2,result.height()/2),QColor(100,40,20)));
            }
        }
    }
    void burstOnlyUploadsLatestAndResizeDoesNotUploadAgain() {
        VideoFrameView view(VideoFrameView::Backend::Auto);view.resize(320,240);view.show();QVERIFY(QTest::qWaitForWindowExposed(&view));
        QTRY_VERIFY(view.usingOpenGL());view.setFrame(quadrants());snapshot(view);const auto initial=view.textureUploads();
        for(int index=0;index<1000;++index){QImage image(16,8,QImage::Format_RGB888);image.fill(QColor(index%255,40,80));view.setFrame(image);}
        QCOMPARE(view.textureUploads(),initial);
        const auto result=snapshot(view);QCOMPARE(view.textureUploads(),initial+1);
        QVERIFY(near(result.pixelColor(result.width()/2,result.height()/2),QColor(999%255,40,80)));
        view.resize(480,300);QTest::qWait(30);snapshot(view);QCOMPARE(view.textureUploads(),initial+1);
    }
    void overlayDoesNotDetachOrChangeSource() {
        for(auto backend:{VideoFrameView::Backend::Raster,VideoFrameView::Backend::Auto}){
            VideoFrameView view(backend);view.resize(320,240);view.show();QVERIFY(QTest::qWaitForWindowExposed(&view));
            const auto frame=quadrants();const auto original=frame.copy();
            view.setFrame(frame,{{QRectF(0.1,0.1,0.5,0.6),"person 95%"},{QRectF(),"YOLO 12ms",true}});
            const auto result=snapshot(view);
            QCOMPARE(view.currentFrame().constBits(),frame.constBits());QCOMPARE(frame,original);
            QVERIFY(result.save(QCoreApplication::applicationDirPath()+ (backend==VideoFrameView::Backend::Auto ? "/render-overlay-gpu.png" : "/render-overlay-raster.png")));
            const auto uploaded=view.textureUploads();view.setFrame(frame);snapshot(view);QCOMPARE(view.textureUploads(),uploaded);
        }
    }
    void clearAndHiddenLatestFrame() {
        VideoFrameView view(VideoFrameView::Backend::Auto);view.resize(320,240);view.show();QVERIFY(QTest::qWaitForWindowExposed(&view));
        QTRY_VERIFY(view.usingOpenGL());view.setFrame(quadrants());snapshot(view);
        view.clear();QVERIFY(view.currentFrame().isNull());const auto empty=snapshot(view);QVERIFY(near(empty.pixelColor(empty.width()/2,empty.height()/2),Qt::black));
        view.hide();const auto uploaded=view.textureUploads();
        for(int index=0;index<20;++index){QImage image(8,8,QImage::Format_RGB888);image.fill(Qt::green);view.setFrame(image);}
        QCOMPARE(view.textureUploads(),uploaded);view.show();QVERIFY(QTest::qWaitForWindowExposed(&view));
        const auto result=snapshot(view);QVERIFY(near(result.pixelColor(result.width()/2,result.height()/2),Qt::green));
    }
    void reparentBetweenWindowsPreservesFrameAndContextCleanup() {
        QWidget first,second;auto* firstLayout=new QVBoxLayout(&first);auto* secondLayout=new QVBoxLayout(&second);
        auto* view=new VideoFrameView(VideoFrameView::Backend::Auto,&first);firstLayout->addWidget(view);view->setFrame(quadrants());
        first.resize(320,240);first.show();QVERIFY(QTest::qWaitForWindowExposed(&first));QTRY_VERIFY(view->usingOpenGL());snapshot(*view);
        firstLayout->removeWidget(view);view->setParent(&second);secondLayout->addWidget(view);second.resize(320,240);second.show();view->show();
        QVERIFY(QTest::qWaitForWindowExposed(&second));QTRY_VERIFY(view->usingOpenGL());
        const auto result=snapshot(*view);QVERIFY(near(result.pixelColor(result.width()/4,result.height()/3),Qt::red));
        QVERIFY(view->findChild<QOpenGLWidget*>()->testAttribute(Qt::WA_TransparentForMouseEvents));
    }
    void sixViewsAndRepeatedDestruction() {
        for(int cycle=0;cycle<4;++cycle){
            QWidget window;auto* layout=new QGridLayout(&window);std::array<VideoFrameView*,6> views{};
            for(int index=0;index<6;++index){auto* view=new VideoFrameView(VideoFrameView::Backend::Auto,&window);views[index]=view;layout->addWidget(view,index/3,index%3);QImage image(64,48,QImage::Format_RGBA8888);image.fill(QColor(25+index*30,60,180));view->setFrame(image);}
            window.resize(720,400);window.show();QVERIFY(QTest::qWaitForWindowExposed(&window));
            for(int index=0;index<6;++index){QTRY_VERIFY(views[index]->usingOpenGL());const auto result=snapshot(*views[index]);QVERIFY(near(result.pixelColor(result.width()/2,result.height()/2),QColor(25+index*30,60,180)));}
        }
    }
    void explicitRasterConfigurationDoesNotCreateGpuWidget() {
        const auto previous=qgetenv("SMARTMEET_PREVIEW_BACKEND");qputenv("SMARTMEET_PREVIEW_BACKEND","raster");
        const auto restore=qScopeGuard([previous]{if(previous.isNull())qunsetenv("SMARTMEET_PREVIEW_BACKEND");else qputenv("SMARTMEET_PREVIEW_BACKEND",previous);});
        VideoFrameView view;QVERIFY(!view.findChild<QOpenGLWidget*>());QVERIFY(!view.usingOpenGL());
    }
    void unsupportedTextureFallsBackWithoutDiscardingImage() {
        VideoFrameView view(VideoFrameView::Backend::Auto);view.resize(320,240);view.show();QVERIFY(QTest::qWaitForWindowExposed(&view));
        QTRY_VERIFY(view.usingOpenGL());QImage image(131072,1,QImage::Format_RGB888);image.fill(Qt::red);
        view.setFrame(image);snapshot(view);QTRY_VERIFY(!view.usingOpenGL());QTRY_VERIFY(!view.findChild<QOpenGLWidget*>());
        QCOMPARE(view.currentFrame().constBits(),image.constBits());
        view.setFrame(quadrants());const auto result=snapshot(view);
        QVERIFY(near(result.pixelColor(result.width()/4,result.height()/3),Qt::red));
    }
};
QTEST_MAIN(RenderingChecks)
#include "test_render.moc"
