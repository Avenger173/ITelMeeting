#include "facelandmarktracker.h"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMutex>
#include <QThread>
#include <QWaitCondition>
#include <opencv2/dnn.hpp>
#include <opencv2/imgproc.hpp>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
qint64 monotonicMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
const QString disabledStatus = QStringLiteral("轮廓效果：未启用");
const QString trackingStatus = QStringLiteral("轮廓效果：单人定位已就绪");

bool verified(const QString& path, const QByteArray& digest) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return false;
    QCryptographicHash hash(QCryptographicHash::Sha256);
    return hash.addData(&file) && hash.result().toHex() == digest;
}

cv::Mat signature(const cv::Mat& frame, const cv::Rect& bounds) {
    if (bounds.width < 2 || bounds.height < 2 || (bounds & cv::Rect(0, 0, frame.cols, frame.rows)) != bounds) return {};
    cv::Mat patch, gray;
    cv::resize(frame(bounds), patch, cv::Size(24, 24), 0, 0, cv::INTER_AREA);
    cv::cvtColor(patch, gray, cv::COLOR_BGR2GRAY);
    cv::GaussianBlur(gray, gray, cv::Size(3, 3), 0.7);
    return gray;
}
}

struct FaceMeshEngine::State {
    QString directory;
    QString error;
    bool attempted = false;
    cv::dnn::Net detector;
    cv::dnn::Net mesh;

    bool initialize() {
        if (attempted) return error.isEmpty();
        attempted = true;
        const QString meshPath = QDir(directory).filePath("face_mesh.onnx");
        const QString detectorPath = QDir(directory).filePath("yunet.onnx");
        if (!verified(meshPath, "3ca77cf59c18e4da0eccb46695bf604683fa564253e3385892981a5c274fb10f")
            || !verified(detectorPath, "8f2383e4dd3cfbb4553ea8718107fc0423210dc964f9f4280604804ed2552fa4")) {
            error = QStringLiteral("轮廓效果不可用：人脸模型缺失或校验失败，基础美颜仍可用"); return false;
        }
        try {
            QFile model(meshPath);
            if (!model.open(QIODevice::ReadOnly)) throw std::runtime_error("mesh unavailable");
            const QByteArray bytes = model.readAll();
            mesh = cv::dnn::readNetFromONNX(bytes.constData(), size_t(bytes.size()));
            mesh.setPreferableBackend(cv::dnn::DNN_BACKEND_OPENCV);
            mesh.setPreferableTarget(cv::dnn::DNN_TARGET_CPU);
            QFile detection(detectorPath);
            if (!detection.open(QIODevice::ReadOnly)) throw std::runtime_error("detector unavailable");
            const QByteArray detectorBytes = detection.readAll();
            detector = cv::dnn::readNetFromONNX(detectorBytes.constData(), size_t(detectorBytes.size()));
            detector.setPreferableBackend(cv::dnn::DNN_BACKEND_OPENCV);
            detector.setPreferableTarget(cv::dnn::DNN_TARGET_CPU);
        } catch (...) { error = QStringLiteral("轮廓效果不可用：人脸模型加载失败，基础美颜仍可用"); return false; }
        return true;
    }

    cv::Mat detect(const cv::Mat& canvas) {
        detector.setInput(cv::dnn::blobFromImage(canvas));
        std::vector<cv::Rect> boxes;
        std::vector<float> scores;
        std::vector<std::array<float, 15>> candidates;
        std::vector<std::string> names;
        for (int stride : {8, 16, 32}) {
            const std::string suffix = std::to_string(stride);
            for (const std::string& prefix : {"cls_", "obj_", "bbox_", "kps_"}) names.push_back(prefix + suffix);
        }
        std::vector<cv::Mat> all;
        detector.forward(all, names);
        if (all.size() != 12) throw std::runtime_error("detector outputs");
        for (int level = 0; level < 3; ++level) {
            const int stride = 8 << level;
            const std::array<cv::Mat, 4> outputs = {all[level * 4], all[level * 4 + 1], all[level * 4 + 2], all[level * 4 + 3]};
            const int columns = canvas.cols / stride, rows = canvas.rows / stride;
            if (outputs.size() != 4 || outputs[0].total() != size_t(columns * rows) || outputs[1].total() != outputs[0].total()
                || outputs[2].total() != outputs[0].total() * 4 || outputs[3].total() != outputs[0].total() * 10) throw std::runtime_error("detector shape");
            const float* classes = outputs[0].ptr<float>();
            const float* objects = outputs[1].ptr<float>();
            const float* bounds = outputs[2].ptr<float>();
            const float* keypoints = outputs[3].ptr<float>();
            for (int row = 0; row < rows; ++row) for (int column = 0; column < columns; ++column) {
                const int index = row * columns + column;
                const float score = std::sqrt(std::clamp(classes[index], 0.0f, 1.0f) * std::clamp(objects[index], 0.0f, 1.0f));
                if (!std::isfinite(score) || score < 0.85f) continue;
                const float width = std::exp(bounds[index * 4 + 2]) * stride, height = std::exp(bounds[index * 4 + 3]) * stride;
                const float horizontal = (column + bounds[index * 4]) * stride - width * 0.5f;
                const float vertical = (row + bounds[index * 4 + 1]) * stride - height * 0.5f;
                if (!std::isfinite(width) || !std::isfinite(height) || width < 1 || height < 1 || width > 640 || height > 640) continue;
                std::array<float, 15> candidate{};
                candidate[0] = horizontal; candidate[1] = vertical; candidate[2] = width; candidate[3] = height; candidate[14] = score;
                for (int point = 0; point < 5; ++point) {
                    candidate[4 + point * 2] = (column + keypoints[index * 10 + point * 2]) * stride;
                    candidate[5 + point * 2] = (row + keypoints[index * 10 + point * 2 + 1]) * stride;
                }
                boxes.emplace_back(cv::Rect2f(horizontal, vertical, width, height));
                scores.push_back(score); candidates.push_back(candidate);
            }
        }
        std::vector<int> retained;
        cv::dnn::NMSBoxes(boxes, scores, 0.85f, 0.3f, retained, 1.0f, 16);
        cv::Mat result(int(retained.size()), 15, CV_32F);
        for (int index = 0; index < int(retained.size()); ++index) std::copy(candidates[retained[index]].begin(), candidates[retained[index]].end(), result.ptr<float>(index));
        return result;
    }
};

FaceMeshEngine::FaceMeshEngine(const QString& directory) : state(std::make_unique<State>()) { state->directory = directory; }
FaceMeshEngine::~FaceMeshEngine() = default;

QString FaceMeshEngine::modelDirectory() {
    QDir application(QCoreApplication::applicationDirPath());
    const QString bundled = application.filePath("models/face");
    if (QFileInfo::exists(application.filePath("package-manifest.json"))) return bundled;
    for (int depth = 0; depth < 7; ++depth) {
        const QString candidate = application.filePath("models/face");
        if (QFileInfo::exists(QDir(candidate).filePath("face_mesh.onnx"))) return candidate;
        if (!application.cdUp()) break;
    }
    return bundled;
}

FaceObservation FaceMeshEngine::infer(const cv::Mat& frame) {
    FaceObservation result;
    if (frame.empty() || frame.type() != CV_8UC3 || frame.dims != 2) { result.status = QStringLiteral("轮廓效果：输入帧无效"); return result; }
    if (!state->initialize()) { result.status = state->error; return result; }
    try {
        const float scale = std::min(320.0f / frame.cols, 320.0f / frame.rows);
        const int width = std::max(1, int(std::round(frame.cols * scale)));
        const int height = std::max(1, int(std::round(frame.rows * scale)));
        const int paddingX = (320 - width) / 2, paddingY = (320 - height) / 2;
        cv::Mat canvas = cv::Mat::zeros(320, 320, CV_8UC3);
        cv::Mat destination = canvas(cv::Rect(paddingX, paddingY, width, height));
        cv::resize(frame, destination, destination.size());
        cv::Mat faces;
        faces = state->detect(canvas);
        if (faces.rows != 1) { result.status = faces.rows ? QStringLiteral("轮廓效果：检测到多人，已暂停形变") : QStringLiteral("轮廓效果：未找到人脸，已暂停形变"); return result; }
        const auto* detection = faces.ptr<float>();
        cv::Rect2f bounds((detection[0] - paddingX) / scale, (detection[1] - paddingY) / scale, detection[2] / scale, detection[3] / scale);
        if (std::min(bounds.width, bounds.height) < 55) { result.status = QStringLiteral("轮廓效果：人脸过小，已暂停形变"); return result; }
        cv::Point2f firstEye((detection[4] - paddingX) / scale, (detection[5] - paddingY) / scale);
        cv::Point2f secondEye((detection[6] - paddingX) / scale, (detection[7] - paddingY) / scale);
        if (firstEye.x > secondEye.x) std::swap(firstEye, secondEye);
        const float angle = float(std::atan2(secondEye.y - firstEye.y, secondEye.x - firstEye.x) * 180.0 / CV_PI);
        if (std::abs(angle) > 35) { result.status = QStringLiteral("轮廓效果：姿态超出范围，已暂停形变"); return result; }
        const cv::Point2f center(bounds.x + bounds.width * 0.5f, bounds.y + bounds.height * 0.5f);
        const float side = std::max(bounds.width, bounds.height) * 1.5f;
        cv::Mat transform = cv::getRotationMatrix2D(center, angle, 192.0 / side);
        transform.at<double>(0, 2) += 96.0 - center.x;
        transform.at<double>(1, 2) += 96.0 - center.y;
        cv::Mat crop, inverse;
        cv::warpAffine(frame, crop, transform, cv::Size(192, 192));
        cv::invertAffineTransform(transform, inverse);
        state->mesh.setInput(cv::dnn::blobFromImage(crop, 1.0 / 255.0, cv::Size(192, 192), {}, true));
        std::vector<cv::Mat> outputs;
        state->mesh.forward(outputs, state->mesh.getUnconnectedOutLayersNames());
        const cv::Mat* points = nullptr;
        float logit = -100.0f;
        for (const auto& output : outputs) {
            if (output.type() != CV_32F) continue;
            if (output.total() == 468 * 3) points = &output;
            else if (output.total() == 1) logit = *output.ptr<float>();
        }
        if (!points || !std::isfinite(logit) || logit < 4.6f) { result.status = QStringLiteral("轮廓效果：定位置信度不足，已暂停形变"); return result; }
        const float* values = points->ptr<float>();
        for (int index = 0; index < 468; ++index) {
            const float horizontal = values[index * 3], vertical = values[index * 3 + 1];
            const cv::Point2f point(float(inverse.at<double>(0, 0) * horizontal + inverse.at<double>(0, 1) * vertical + inverse.at<double>(0, 2)),
                                    float(inverse.at<double>(1, 0) * horizontal + inverse.at<double>(1, 1) * vertical + inverse.at<double>(1, 2)));
            if (!std::isfinite(point.x) || !std::isfinite(point.y) || point.x < 0 || point.y < 0 || point.x >= frame.cols || point.y >= frame.rows) {
                result.status = QStringLiteral("轮廓效果：人脸靠近边缘，已暂停形变"); return result;
            }
            result.landmarks[index] = {point.x / frame.cols, point.y / frame.rows};
        }
        auto& geometry = result.geometry;
        geometry.center = result.landmarks[1];
        const std::array<int, 4> cheekIndices = {132, 361, 172, 397};
        for (int index = 0; index < 4; ++index) geometry.cheeks[index] = result.landmarks[cheekIndices[index]];
        geometry.eyes[0] = (result.landmarks[33] + result.landmarks[133] + result.landmarks[159] + result.landmarks[145]) * 0.25f;
        geometry.eyes[1] = (result.landmarks[362] + result.landmarks[263] + result.landmarks[386] + result.landmarks[374]) * 0.25f;
        const auto distance = [&](int first, int second) {
            const auto delta = result.landmarks[first] - result.landmarks[second];
            return float(cv::norm(cv::Point2f(delta.x * frame.cols, delta.y * frame.rows)));
        };
        geometry.faceWidth = distance(234, 454) / frame.cols;
        geometry.eyeRadii = {distance(33, 133) * 0.85f / frame.cols, distance(362, 263) * 0.85f / frame.cols};
        if (distance(159, 145) < 2) geometry.eyeRadii[0] = 0;
        if (distance(386, 374) < 2) geometry.eyeRadii[1] = 0;
        const float eyeDistance = float(cv::norm(firstEye - secondEye));
        if (eyeDistance < bounds.width * 0.2f || geometry.faceWidth < 0.08f || geometry.faceWidth > 0.9f
            || std::abs(geometry.center.x - (geometry.eyes[0].x + geometry.eyes[1].x) * 0.5f) > geometry.faceWidth * 0.22f) {
            result.status = QStringLiteral("轮廓效果：姿态不稳定，已暂停形变"); return result;
        }
        result.bounds = cv::Rect(bounds) & cv::Rect(0, 0, frame.cols, frame.rows);
        result.signature = signature(frame, result.bounds);
        geometry.valid = !result.signature.empty();
        if (!geometry.usable()) { geometry.valid = false; result.status = QStringLiteral("轮廓效果：定位不稳定，已暂停形变"); return result; }
        result.status = trackingStatus;
    } catch (...) { result = {}; result.status = QStringLiteral("轮廓效果：推理失败，已暂停形变"); }
    return result;
}

bool FaceMeshEngine::matchesFrame(const cv::Mat& frame, const FaceObservation& observation) {
    if (!observation.geometry.valid || observation.signature.empty()) return false;
    const cv::Mat current = signature(frame, observation.bounds);
    if (current.empty()) return false;
    cv::Mat difference;
    cv::absdiff(current, observation.signature, difference);
    return cv::mean(difference)[0] < 22.0;
}

struct FaceLandmarkTracker::Worker : QThread {
    QMutex mutex;
    QWaitCondition condition;
    QString directory;
    cv::Mat pending;
    quint64 source = 0, generation = 0;
    qint64 submittedAt = 0, lastSubmission = -1000, observedAt = 0;
    cv::Size frameSize;
    FaceObservation latest;
    bool stopping = false;

    void run() override {
        FaceMeshEngine engine(directory);
        for (;;) {
            cv::Mat image;
            quint64 requestGeneration;
            qint64 capturedAt;
            {
                QMutexLocker guard(&mutex);
                while (!stopping && pending.empty()) condition.wait(&mutex);
                if (stopping) return;
                image = pending; pending.release();
                requestGeneration = generation; capturedAt = submittedAt;
            }
            const qint64 startedAt = monotonicMs();
            auto result = engine.infer(image);
            result.inferenceMs = monotonicMs() - startedAt;
            QMutexLocker guard(&mutex);
            if (stopping || requestGeneration != generation) continue;
            if (result.geometry.usable() && latest.geometry.usable() && capturedAt - observedAt < 180
                && cv::norm(result.geometry.center - latest.geometry.center) < result.geometry.faceWidth * 0.12f
                && std::abs(result.geometry.faceWidth - latest.geometry.faceWidth) < result.geometry.faceWidth * 0.2f) {
                auto& geometry = result.geometry;
                geometry.center = geometry.center * 0.7f + latest.geometry.center * 0.3f;
                for (int index = 0; index < 4; ++index) geometry.cheeks[index] = geometry.cheeks[index] * 0.7f + latest.geometry.cheeks[index] * 0.3f;
                for (int index = 0; index < 2; ++index) {
                    geometry.eyes[index] = geometry.eyes[index] * 0.7f + latest.geometry.eyes[index] * 0.3f;
                    geometry.eyeRadii[index] = geometry.eyeRadii[index] * 0.7f + latest.geometry.eyeRadii[index] * 0.3f;
                }
                geometry.faceWidth = geometry.faceWidth * 0.7f + latest.geometry.faceWidth * 0.3f;
            }
            latest = std::move(result);
            observedAt = capturedAt;
        }
    }
};

FaceLandmarkTracker::FaceLandmarkTracker(const QString& directory) : worker(std::make_unique<Worker>()) {
    worker->directory = directory;
    worker->latest.status = disabledStatus;
}
FaceLandmarkTracker::~FaceLandmarkTracker() { stop(); }

void FaceLandmarkTracker::submit(const cv::Mat& frame, quint64 source) {
    if (frame.empty() || frame.type() != CV_8UC3) return;
    QMutexLocker guard(&worker->mutex);
    if (worker->stopping) return;
    if (source != worker->source || frame.size() != worker->frameSize) {
        ++worker->generation; worker->latest = {}; worker->pending.release();
        worker->frameSize = frame.size(); worker->source = source; worker->lastSubmission = -1000;
    }
    const qint64 now = monotonicMs();
    if (now - worker->lastSubmission < 90) return;
    worker->pending = frame.clone();
    worker->submittedAt = now; worker->lastSubmission = now;
    if (!worker->isRunning()) worker->start();
    worker->condition.wakeOne();
}

FaceObservation FaceLandmarkTracker::current(const cv::Mat& frame, quint64 source) {
    FaceObservation result;
    qint64 observedAt;
    {
        QMutexLocker guard(&worker->mutex);
        if (worker->source != source || worker->frameSize != frame.size()) { result.status = disabledStatus; return result; }
        result = worker->latest; observedAt = worker->observedAt;
    }
    if (result.status.isEmpty() || result.status == disabledStatus) result.status = QStringLiteral("轮廓效果：正在准备单人定位");
    if (result.geometry.valid && monotonicMs() - observedAt > 180) {
        result.geometry.valid = false; result.status = QStringLiteral("轮廓效果：定位结果过期，已暂停形变");
    } else if (result.geometry.valid && !FaceMeshEngine::matchesFrame(frame, result)) {
        result.geometry.valid = false; result.status = QStringLiteral("轮廓效果：画面变化较快，正在重新定位");
    }
    return result;
}

void FaceLandmarkTracker::reset() {
    QMutexLocker guard(&worker->mutex);
    ++worker->generation; worker->pending.release(); worker->latest = {};
    worker->latest.status = disabledStatus; worker->lastSubmission = -1000;
}

void FaceLandmarkTracker::stop() {
    {
        QMutexLocker guard(&worker->mutex);
        worker->stopping = true; worker->pending.release(); worker->condition.wakeOne();
    }
    worker->wait();
}
