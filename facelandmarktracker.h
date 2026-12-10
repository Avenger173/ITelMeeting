#pragma once

#include "facegeometry.h"
#include <QString>
#include <memory>

struct FaceObservation {
    FaceGeometry geometry;
    std::array<cv::Point2f, 468> landmarks{};
    cv::Rect bounds;
    cv::Mat signature;
    QString status;
    qint64 inferenceMs = 0;
};

class FaceMeshEngine {
public:
    explicit FaceMeshEngine(const QString& directory);
    ~FaceMeshEngine();
    FaceObservation infer(const cv::Mat& frame);
    static QString modelDirectory();
    static bool matchesFrame(const cv::Mat& frame, const FaceObservation& observation);
private:
    struct State;
    std::unique_ptr<State> state;
};

class FaceLandmarkTracker {
public:
    explicit FaceLandmarkTracker(const QString& directory = FaceMeshEngine::modelDirectory());
    ~FaceLandmarkTracker();
    void submit(const cv::Mat& frame, quint64 source);
    FaceObservation current(const cv::Mat& frame, quint64 source);
    void reset();
    void stop();
private:
    struct Worker;
    std::unique_ptr<Worker> worker;
};
