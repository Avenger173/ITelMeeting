#pragma once

#include "beautysettings.h"
#include "facegeometry.h"
#include <QString>
#include <memory>
#include <opencv2/core.hpp>

class GpuBeautyProcessor {
public:
    explicit GpuBeautyProcessor(bool enabled = true);
    ~GpuBeautyProcessor();
    GpuBeautyProcessor(const GpuBeautyProcessor&) = delete;
    GpuBeautyProcessor& operator=(const GpuBeautyProcessor&) = delete;
    bool process(cv::Mat& frame, const BeautySettings& settings, const FaceGeometry& face = {});
    void release();
    bool failed() const;
    QString description() const;

private:
    struct State;
    std::unique_ptr<State> state;
};

void applyCustomBeautyCpu(cv::Mat& frame, const BeautySettings& settings);
