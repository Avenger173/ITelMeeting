#pragma once

#include <opencv2/core.hpp>
#include <array>
#include <cmath>

struct FaceGeometry {
    bool valid = false;
    cv::Point2f center;
    std::array<cv::Point2f, 4> cheeks{};
    std::array<cv::Point2f, 2> eyes{};
    std::array<float, 2> eyeRadii{};
    float faceWidth = 0.0f;
    bool usable() const {
        const auto inside = [](const cv::Point2f& point) {
            return std::isfinite(point.x) && std::isfinite(point.y) && point.x >= 0 && point.y >= 0 && point.x <= 1 && point.y <= 1;
        };
        if (!valid || !inside(center) || !std::isfinite(faceWidth) || faceWidth < 0.05f || faceWidth > 0.9f) return false;
        for (const auto& cheek : cheeks) if (!inside(cheek)) return false;
        if (!inside(eyes[0]) || !inside(eyes[1]) || cv::norm(eyes[1] - eyes[0]) < faceWidth * 0.15f) return false;
        for (float radius : eyeRadii) if (!std::isfinite(radius) || radius < 0 || radius > faceWidth * 0.4f) return false;
        return true;
    }
};
