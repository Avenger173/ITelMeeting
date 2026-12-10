#include "../../gpubeautyprocessor.h"
#include "../../beautysettingsdialog.h"
#include "../../facelandmarktracker.h"
#include <QtTest>
#include <QComboBox>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPushButton>
#include <QSignalSpy>
#include <QSlider>
#include <QThread>
#include <opencv2/imgproc.hpp>
#include <opencv2/imgcodecs.hpp>
#include <functional>
#include <QImage>
#include <QLabel>

class BeautyWorker : public QThread {
public:
    std::function<void()> action;
    void run() override { action(); }
};

class BeautyChecks : public QObject {
    Q_OBJECT
    cv::Mat sample(int width, int height) {
        cv::Mat result(height, width, CV_8UC3);
        cv::RNG random(20261210);
        random.fill(result, cv::RNG::UNIFORM, cv::Scalar(55, 90, 145), cv::Scalar(135, 165, 230));
        return result;
    }
private slots:
    void configurationClampsAndMasterZeroBypasses() {
        const auto bounded = BeautySettings{-90, 500, 40, 30, 90, 300}.normalized();
        QCOMPARE(bounded.smoothing, 0); QCOMPARE(bounded.whitening, 100); QCOMPARE(bounded.filter, 4);
        QVERIFY(!bounded.scaled(0).active());
        QVERIFY(!BeautySettings::preset(0, 100).active());
        QVERIFY(BeautySettings::preset(4, 100).smoothing > BeautySettings::preset(1, 100).smoothing);
        cv::Mat frame = sample(17, 13), original = frame.clone();
        GpuBeautyProcessor processor;
        QVERIFY(processor.process(frame, {}));
        QCOMPARE(cv::norm(frame, original, cv::NORM_INF), 0.0);
        applyCustomBeautyCpu(frame, {});
        QCOMPARE(cv::norm(frame, original, cv::NORM_INF), 0.0);
    }

    void cpuSkinAdjustmentsDoNotWhitenFlatBlueBackground() {
        cv::Mat blue(13, 17, CV_8UC3, cv::Scalar(220, 70, 10)), original = blue.clone();
        applyCustomBeautyCpu(blue, {60, 100, 100, 0, 0, 100});
        QCOMPARE(cv::norm(blue, original, cv::NORM_INF), 0.0);
        cv::Mat skin(13, 17, CV_8UC3, cv::Scalar(105, 145, 200)), previous = skin.clone();
        applyCustomBeautyCpu(skin, {0, 100, 0, 0, 0, 100});
        QVERIFY(cv::mean(skin)[2] > cv::mean(previous)[2]);
    }

    void explicitCpuModeDoesNotCreateAGraphicsContext() {
        GpuBeautyProcessor disabled(false);
        cv::Mat frame = sample(17, 13), original = frame.clone();
        QVERIFY(disabled.failed());
        QVERIFY(!disabled.process(frame, BeautySettings::preset(1, 100)));
        QCOMPARE(cv::norm(frame, original, cv::NORM_INF), 0.0);
    }

    void cpuHandlesRoiAndTinyFrames() {
        cv::Mat parent(25, 31, CV_8UC3, cv::Scalar(30, 50, 100)), expected = parent.clone();
        cv::Mat roi = parent(cv::Rect(2, 3, 17, 13));
        applyCustomBeautyCpu(roi, {35, 15, 10, 10, 3, 70});
        QCOMPARE(parent.at<cv::Vec3b>(0, 0), expected.at<cv::Vec3b>(0, 0));
        QVERIFY(cv::norm(parent, expected, cv::NORM_INF) > 0);
        cv::Mat thin(1, 1001, CV_8UC3, cv::Scalar(110, 150, 200));
        applyCustomBeautyCpu(thin, {60, 10, 5, 0, 1, 50});
        QCOMPARE(thin.cols, 1001);
    }

    void gpuPreservesOrientationChannelsAndPaddedRows() {
        cv::Mat parent = sample(31, 25);
        cv::Mat frame = parent(cv::Rect(3, 2, 17, 13));
        cv::Mat expected = frame.clone();
        const BeautySettings settings{0, 0, 0, 0, 1, 70};
        applyCustomBeautyCpu(expected, settings);
        GpuBeautyProcessor processor;
        QVERIFY2(processor.process(frame, settings), qPrintable(processor.description()));
        qInfo() << "GPU:" << processor.description();
        QVERIFY(cv::norm(frame, expected, cv::NORM_INF) <= 2.0);
        for (const cv::Size size : {cv::Size(7, 5), cv::Size(128, 72), cv::Size(9, 11)}) {
            frame = sample(size.width, size.height); expected = frame.clone();
            applyCustomBeautyCpu(expected, settings);
            QVERIFY(processor.process(frame, settings));
            QVERIFY(cv::norm(frame, expected, cv::NORM_INF) <= 2.0);
        }
    }

    void gpuAndCpuColorControlsAgreeWithoutSmoothing() {
        for (int filter = 0; filter <= 4; ++filter) {
            cv::Mat frame = sample(37, 23), expected = frame.clone();
            const BeautySettings settings{0, 65, 45, 0, filter, 80};
            applyCustomBeautyCpu(expected, settings);
            GpuBeautyProcessor processor;
            QVERIFY2(processor.process(frame, settings), qPrintable(processor.description()));
            QVERIFY2(cv::norm(frame, expected, cv::NORM_INF) <= 2.0, "Color operations differ from the CPU reference");
        }
    }

    void gpuSmoothingReducesTextureAndPreservesDimensions() {
        cv::Mat frame = sample(128, 72), original = frame.clone();
        GpuBeautyProcessor processor;
        QVERIFY2(processor.process(frame, {100, 0, 0, 0, 0, 100}), qPrintable(processor.description()));
        cv::Scalar beforeMean, beforeDeviation, afterMean, afterDeviation;
        cv::meanStdDev(original, beforeMean, beforeDeviation);
        cv::meanStdDev(frame, afterMean, afterDeviation);
        QVERIFY(afterDeviation[1] < beforeDeviation[1]);
        QCOMPARE(frame.size(), original.size());
    }

    void invalidFormatsAndUnavailableGpuLeaveInputUsable() {
        GpuBeautyProcessor processor;
        cv::Mat empty, gray(5, 7, CV_8UC1, cv::Scalar(40));
        QVERIFY(!processor.process(empty, BeautySettings::preset(1, 100)));
        QVERIFY(!processor.process(gray, BeautySettings::preset(1, 100)));
        bool fallbackWorked = false;
        auto* thread = new BeautyWorker;
        thread->action = [&] {
            GpuBeautyProcessor unavailable;
            cv::Mat frame = sample(32, 24), original = frame.clone();
            if (!unavailable.process(frame, {0, 50, 0, 0, 1, 50}) && unavailable.failed()
                && cv::norm(frame, original, cv::NORM_INF) == 0.0) {
                applyCustomBeautyCpu(frame, {0, 50, 0, 0, 1, 50});
                fallbackWorked = cv::norm(frame, original, cv::NORM_INF) > 0.0;
            }
        };
        thread->start(); QVERIFY(thread->wait(10000)); delete thread;
        QVERIFY(fallbackWorked);
    }

    void guiSurfaceWorkerContextAndRepeatedTeardown() {
        for (int iteration = 0; iteration < 8; ++iteration) {
            GpuBeautyProcessor processor;
            bool processed = false;
            auto* thread = new BeautyWorker;
            thread->action = [&] {
                cv::Mat frame = sample(63, 47);
                processed = processor.process(frame, BeautySettings::preset(4, 70));
                processor.release();
            };
            thread->start(); QVERIFY(thread->wait(15000)); delete thread;
            QVERIFY2(processed, qPrintable(processor.description()));
        }
    }

    void panelUpdatesAreBoundedAndDoNotFireOnInitialization() {
        BeautySettingsDialog dialog;
        QSignalSpy changes(&dialog, &BeautySettingsDialog::settingsChanged);
        QSignalSpy disabled(&dialog, &BeautySettingsDialog::disableRequested);
        QSignalSpy master(&dialog, &BeautySettingsDialog::masterStrengthChanged);
        dialog.setMasterStrength(55);
        QCOMPARE(master.size(), 0);
        dialog.findChild<QSlider*>("beautyMasterStrengthSlider")->setValue(25);
        QCOMPARE(master.size(), 1);
        QCOMPARE(master.first().first().toInt(), 25);
        dialog.setSettings({200, -5, 25, 18, 4, 60});
        QCOMPARE(changes.size(), 0);
        QCOMPARE(dialog.settings().smoothing, 100);
        dialog.findChild<QSlider*>("whiteningSlider")->setValue(22);
        QCOMPARE(changes.size(), 1);
        dialog.findChild<QComboBox*>("beautyFilterSelector")->setCurrentIndex(2);
        QCOMPARE(changes.size(), 2);
        dialog.findChild<QPushButton*>("resetBeautyButton")->click();
        QCOMPARE(changes.size(), 3);
        dialog.findChild<QPushButton*>("disableBeautyButton")->click();
        QCOMPARE(disabled.size(), 1);
        dialog.findChild<QSlider*>("slimFaceSlider")->setValue(30);
        dialog.findChild<QSlider*>("eyeEnlargeSlider")->setValue(35);
        QCOMPARE(dialog.settings().slimFace, 30); QCOMPARE(dialog.settings().eyeEnlarge, 35);
        dialog.setFaceStatus(QStringLiteral("轮廓效果：测试状态"));
        QVERIFY(dialog.findChild<QLabel*>("faceTrackingStatus")->text().contains(QStringLiteral("测试状态")));
        dialog.show(); QTest::qWait(100);
        QVERIFY(dialog.grab().save(QCoreApplication::applicationDirPath() + "/beauty-panel.png"));
    }

    void geometryControlsAreBoundedAndRequireValidLandmarks() {
        const auto settings = BeautySettings{0,0,0,0,0,0,200,-10}.normalized();
        QCOMPARE(settings.slimFace, 100); QCOMPARE(settings.eyeEnlarge, 0);
        QVERIFY(settings.active()); QVERIFY(!settings.scaled(0).active()); QVERIFY(!settings.colorActive());
        cv::Mat frame = sample(128, 96), original = frame.clone();
        GpuBeautyProcessor processor;
        QVERIFY(processor.process(frame, settings));
        QCOMPARE(cv::norm(frame, original, cv::NORM_INF), 0.0);
        applyCustomBeautyCpu(frame, settings);
        QCOMPARE(cv::norm(frame, original, cv::NORM_INF), 0.0);
        FaceGeometry malformed; malformed.valid = true;
        QVERIFY(!malformed.usable());
        QVERIFY(processor.process(frame, settings, malformed));
        QCOMPARE(cv::norm(frame, original, cv::NORM_INF), 0.0);
    }

    void gpuGeometryIsLocalizedAndHasAnOffBypass() {
        FaceGeometry face;
        face.valid = true; face.center = {0.5f, 0.5f}; face.faceWidth = 0.5f;
        face.cheeks = {cv::Point2f(0.28f,0.55f), cv::Point2f(0.72f,0.55f), cv::Point2f(0.35f,0.68f), cv::Point2f(0.65f,0.68f)};
        face.eyes = {cv::Point2f(0.4f,0.35f), cv::Point2f(0.6f,0.35f)};
        face.eyeRadii = {0.065f,0.065f};
        QVERIFY(face.usable());
        cv::Mat frame = sample(320,240), original = frame.clone();
        GpuBeautyProcessor processor;
        QVERIFY(processor.process(frame, {0,0,0,0,0,0,90,90}, face));
        QVERIFY(cv::norm(frame, original, cv::NORM_INF) > 5);
        QCOMPARE(cv::norm(frame(cv::Rect(0,0,32,24)), original(cv::Rect(0,0,32,24)), cv::NORM_INF), 0.0);
        frame = original.clone();
        QVERIFY(processor.process(frame, {}, face));
        QCOMPARE(cv::norm(frame, original, cv::NORM_INF), 0.0);
        face.eyes[1] = face.eyes[0];
        QVERIFY(!face.usable());
    }

    void missingFaceModelsNeverAffectBasicBeauty() {
        FaceMeshEngine missing(QCoreApplication::applicationDirPath()+"/missing-face-models-fixture");
        const auto result = missing.infer(sample(64,64));
        QVERIFY(!result.geometry.valid);
        QVERIFY(result.status.contains(QStringLiteral("不可用")));
    }

    void optionalRealModelsSingleMultipleAndLostFace() {
        const QString path = qEnvironmentVariable("SMARTMEET_FACE_TEST_IMAGE");
        if (path.isEmpty()) QSKIP("Set SMARTMEET_FACE_TEST_IMAGE to the public NASA fixture");
        const cv::Mat image = cv::imread(path.toStdString());
        QVERIFY(!image.empty());
        FaceMeshEngine engine(FaceMeshEngine::modelDirectory());
        QElapsedTimer timer; timer.start();
        const auto face = engine.infer(image);
        qInfo() << "First real detection/mesh ms:" << timer.elapsed() << face.status;
        QVERIFY2(face.geometry.usable(), qPrintable(face.status));
        timer.restart();
        for (int iteration = 0; iteration < 5; ++iteration) QVERIFY(engine.infer(image).geometry.usable());
        qInfo() << "Warm real inference average ms:" << timer.elapsed() / 5.0;
        QVERIFY(FaceMeshEngine::matchesFrame(image, face));
        QVERIFY(!FaceMeshEngine::matchesFrame(cv::Mat::zeros(image.size(), image.type()), face));
        cv::Mat annotated = image.clone();
        for (const auto& point : face.landmarks) cv::circle(annotated, cv::Point(int(point.x*image.cols),int(point.y*image.rows)),1,cv::Scalar(0,220,0));
        QVERIFY(QImage(annotated.data, annotated.cols, annotated.rows, int(annotated.step), QImage::Format_BGR888).copy().save(QCoreApplication::applicationDirPath()+"/face-mesh-test.png"));
        cv::Mat changed = image.clone();
        GpuBeautyProcessor processor;
        QVERIFY(processor.process(changed,{0,0,0,0,0,0,80,80},face.geometry));
        QVERIFY(cv::norm(changed,image,cv::NORM_INF)>0);
        QVERIFY(QImage(changed.data,changed.cols,changed.rows,int(changed.step),QImage::Format_BGR888).copy().save(QCoreApplication::applicationDirPath()+"/face-warp-test.png"));
        const auto absent = engine.infer(cv::Mat::zeros(image.size(),image.type()));
        QVERIFY(!absent.geometry.valid);
        cv::Mat multiple; cv::hconcat(image,image,multiple);
        const auto ambiguous = engine.infer(multiple);
        QVERIFY2(!ambiguous.geometry.valid && ambiguous.status.contains(QStringLiteral("多人")),qPrintable(ambiguous.status));
        FaceLandmarkTracker tracker;
        timer.restart();
        for (int iteration = 0; iteration < 40; ++iteration) tracker.submit(image,7);
        qInfo() << "40 rate-limited submissions ms:" << timer.elapsed();
        timer.restart();
        bool ready = false;
        FaceObservation observation;
        while (timer.elapsed() < 10000) {
            tracker.submit(image, 7);
            observation = tracker.current(image, 7);
            if (observation.geometry.usable()) { ready = true; break; }
            QTest::qWait(30);
        }
        qInfo() << "Worker inference ms:" << observation.inferenceMs << observation.status;
        QVERIFY2(ready, qPrintable(observation.status));
        QVERIFY(!tracker.current(image, 8).geometry.valid);
        QTest::qWait(220);
        QVERIFY(!tracker.current(image, 7).geometry.valid);
        tracker.reset();
        QVERIFY(!tracker.current(image,7).geometry.valid);
        tracker.submit(cv::Mat::zeros(image.size(),image.type()),9);
        QVERIFY(!tracker.current(image,9).geometry.valid);
        tracker.stop();
    }

    void optionalMeasuredRoundTripBenchmark() {
        if (!qEnvironmentVariableIsSet("SMARTMEET_BEAUTY_BENCHMARK")) QSKIP("Optional measured CPU/GPU benchmark");
        QJsonArray results;
        for (const cv::Size size : {cv::Size(1280, 720), cv::Size(1920, 1080)}) {
            const cv::Mat original = sample(size.width, size.height);
            GpuBeautyProcessor processor;
            const BeautySettings settings{65, 20, 10, 15, 1, 50};
            cv::Mat warmup = original.clone();
            QVERIFY2(processor.process(warmup, settings), qPrintable(processor.description()));
            std::vector<double> gpuTimes, cpuTimes;
            for (int iteration = 0; iteration < 12; ++iteration) {
                cv::Mat frame = original.clone();
                QElapsedTimer timer; timer.start();
                QVERIFY(processor.process(frame, settings));
                gpuTimes.push_back(timer.nsecsElapsed() / 1000000.0);
                frame = original.clone(); timer.restart();
                applyCustomBeautyCpu(frame, settings);
                cpuTimes.push_back(timer.nsecsElapsed() / 1000000.0);
            }
            std::sort(gpuTimes.begin(), gpuTimes.end()); std::sort(cpuTimes.begin(), cpuTimes.end());
            results.append(QJsonObject{{"width", size.width}, {"height", size.height}, {"gpu_median_ms", gpuTimes[6]}, {"cpu_median_ms", cpuTimes[6]}, {"renderer", processor.description()}});
        }
        QFile report(QCoreApplication::applicationDirPath() + "/beauty-benchmark.json");
        QVERIFY(report.open(QIODevice::WriteOnly)); report.write(QJsonDocument(results).toJson());
    }
};

QTEST_MAIN(BeautyChecks)
#include "test_beauty.moc"
