#include "../../gpubeautyprocessor.h"
#include "../../beautysettingsdialog.h"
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
#include <functional>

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
        dialog.show(); QTest::qWait(100);
        QVERIFY(dialog.grab().save(QCoreApplication::applicationDirPath() + "/beauty-panel.png"));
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
