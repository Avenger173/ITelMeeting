#include "gpubeautyprocessor.h"
#include <QGuiApplication>
#include <QOffscreenSurface>
#include <QOpenGLContext>
#include <QOpenGLFramebufferObject>
#include <QOpenGLFunctions>
#include <QOpenGLShaderProgram>
#include <QPointer>
#include <QThread>
#include <QVector2D>
#include <opencv2/imgproc.hpp>
#include <cmath>

namespace {
const char* vertexShader = R"(
#version 120
attribute vec2 position;
varying vec2 coordinate;
void main() {
    coordinate = (position + 1.0) * 0.5;
    gl_Position = vec4(position, 0.0, 1.0);
}
)";

const char* smoothShader = R"(
#version 120
uniform sampler2D sourceTexture;
uniform vec2 direction;
varying vec2 coordinate;
void main() {
    vec3 center = texture2D(sourceTexture, coordinate).rgb;
    vec3 accumulated = center;
    float total = 1.0;
    for (int offset = -4; offset <= 4; ++offset) {
        if (offset == 0) continue;
        vec3 sampleColor = texture2D(sourceTexture, coordinate + direction * float(offset)).rgb;
        vec3 difference = sampleColor - center;
        float weight = exp(-float(offset * offset) / 9.0) / (1.0 + dot(difference, difference) * 90.0);
        accumulated += sampleColor * weight;
        total += weight;
    }
    gl_FragColor = vec4(accumulated / total, 1.0);
}
)";

const char* compositeShader = R"(
#version 120
uniform sampler2D sourceTexture;
uniform sampler2D smoothTexture;
uniform vec2 pixelSize;
uniform float smoothing;
uniform float whitening;
uniform float rosy;
uniform float sharpen;
uniform int filterKind;
uniform float filterStrength;
varying vec2 coordinate;
float skinWeight(vec3 color) {
    float chromaRed = dot(color, vec3(0.5, -0.418688, -0.081312)) + 0.5;
    float chromaBlue = dot(color, vec3(-0.168736, -0.331264, 0.5)) + 0.5;
    float luminance = dot(color, vec3(0.299, 0.587, 0.114));
    return smoothstep(0.49, 0.55, chromaRed) * (1.0 - smoothstep(0.72, 0.82, chromaRed))
         * smoothstep(0.23, 0.32, chromaBlue) * (1.0 - smoothstep(0.52, 0.59, chromaBlue))
         * smoothstep(0.04, 0.12, luminance);
}
void main() {
    vec3 original = texture2D(sourceTexture, coordinate).rgb;
    vec3 softened = texture2D(smoothTexture, coordinate).rgb;
    float skin = skinWeight(original);
    vec3 result = mix(original, softened, smoothing * skin * 0.85);
    result += (sqrt(max(result, vec3(0.0))) - result) * whitening * skin * 0.4;
    result += vec3(0.05, -0.009, 0.012) * rosy * skin;
    vec3 neighbours = (texture2D(sourceTexture, coordinate + vec2(pixelSize.x, 0.0)).rgb
                     + texture2D(sourceTexture, coordinate - vec2(pixelSize.x, 0.0)).rgb
                     + texture2D(sourceTexture, coordinate + vec2(0.0, pixelSize.y)).rgb
                     + texture2D(sourceTexture, coordinate - vec2(0.0, pixelSize.y)).rgb) * 0.25;
    result += (original - neighbours) * sharpen * 0.45;
    vec3 filtered = result;
    if (filterKind == 1) filtered = result * vec3(1.035, 1.0, 0.965) + vec3(0.014);
    if (filterKind == 2) filtered = (result - 0.5) * 1.025 + 0.5 + vec3(-0.012, 0.002, 0.018);
    if (filterKind == 3) {
        float luminance = dot(result, vec3(0.299, 0.587, 0.114));
        filtered = (mix(vec3(luminance), result, 1.08) - 0.5) * 1.04 + 0.5;
    }
    if (filterKind == 4) {
        float luminance = dot(result, vec3(0.299, 0.587, 0.114));
        filtered = mix(vec3(luminance), result, 0.75) * vec3(1.03, 0.99, 0.92) * 0.94 + 0.035;
    }
    gl_FragColor = vec4(clamp(mix(result, filtered, filterStrength), 0.0, 1.0), 1.0);
}
)";

const char* warpShader = R"(
#version 120
uniform sampler2D sourceTexture;
uniform vec2 pixelSize;
uniform vec2 faceCenter;
uniform vec2 cheeks[4];
uniform vec2 eyes[2];
uniform float eyeRadii[2];
uniform float faceWidth;
uniform float slim;
uniform float enlarge;
varying vec2 coordinate;
void main() {
    vec2 position = coordinate / pixelSize - vec2(0.5);
    vec2 axis = normalize(eyes[1] - eyes[0]);
    float radius = faceWidth * 0.20;
    for (int index = 0; index < 4; ++index) {
        float amount = max(0.0, 1.0 - distance(position, cheeks[index]) / radius);
        float lateral = dot(cheeks[index] - faceCenter, axis);
        position += axis * lateral * slim * 0.09 * amount * amount;
    }
    for (int index = 0; index < 2; ++index) {
        if (eyeRadii[index] > 0.0) {
            vec2 relative = position - eyes[index];
            float amount = max(0.0, 1.0 - length(relative) / eyeRadii[index]);
            position = eyes[index] + relative * (1.0 - enlarge * 0.16 * amount * amount);
        }
    }
    gl_FragColor = texture2D(sourceTexture, (position + vec2(0.5)) * pixelSize);
}
)";

float smoothStep(float lower, float upper, float value) {
    const float fraction = std::clamp((value - lower) / (upper - lower), 0.0f, 1.0f);
    return fraction * fraction * (3.0f - 2.0f * fraction);
}
}

struct GpuBeautyProcessor::State {
    QPointer<QOffscreenSurface> surface;
    std::unique_ptr<QOpenGLContext> context;
    std::unique_ptr<QOpenGLShaderProgram> smoothingProgram, compositeProgram, warpProgram;
    std::unique_ptr<QOpenGLFramebufferObject> horizontal, vertical, output, warped;
    GLuint texture = 0;
    QSize size;
    QString renderer;
    QString error;

    bool initialize() {
        if (!error.isEmpty()) return false;
        if (context) {
            if (surface && context->makeCurrent(surface)) return true;
            error = QStringLiteral("OpenGL 上下文已失效"); return false;
        }
        if (!surface || !surface->isValid()) { error = QStringLiteral("离屏表面不可用"); return false; }
        context = std::make_unique<QOpenGLContext>();
        context->setFormat(surface->format());
        if (!context->create() || context->isOpenGLES() || !context->makeCurrent(surface)) {
            error = QStringLiteral("OpenGL 上下文不可用"); return false;
        }
        auto* functions = context->functions();
        functions->initializeOpenGLFunctions();
        renderer = QString::fromLatin1(reinterpret_cast<const char*>(functions->glGetString(GL_RENDERER)));
        if (renderer.isEmpty()) { error = QStringLiteral("OpenGL 驱动信息不可用"); return false; }
        for (const QString& software : {QStringLiteral("llvmpipe"), QStringLiteral("softpipe"), QStringLiteral("GDI Generic"), QStringLiteral("SwiftShader")}) {
            if (renderer.contains(software, Qt::CaseInsensitive)) {
                error = QStringLiteral("检测到软件 OpenGL，使用 CPU 兼容处理"); return false;
            }
        }
        smoothingProgram = std::make_unique<QOpenGLShaderProgram>();
        compositeProgram = std::make_unique<QOpenGLShaderProgram>();
        warpProgram = std::make_unique<QOpenGLShaderProgram>();
        for (auto* program : {smoothingProgram.get(), compositeProgram.get(), warpProgram.get()}) {
            if (!program->addShaderFromSourceCode(QOpenGLShader::Vertex, vertexShader)
                || !program->addShaderFromSourceCode(QOpenGLShader::Fragment, program == smoothingProgram.get() ? smoothShader : program == warpProgram.get() ? warpShader : compositeShader)
                || !program->link()) { error = QStringLiteral("美颜着色器编译失败"); return false; }
        }
        functions->glGenTextures(1, &texture);
        functions->glBindTexture(GL_TEXTURE_2D, texture);
        functions->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        functions->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        functions->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        functions->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        return true;
    }

    bool resize(const QSize& requested) {
        if (size == requested && output) return true;
        GLint maximum = 0;
        context->functions()->glGetIntegerv(GL_MAX_TEXTURE_SIZE, &maximum);
        if (requested.width() > maximum || requested.height() > maximum) return false;
        horizontal = std::make_unique<QOpenGLFramebufferObject>(requested);
        warped.reset();
        vertical = std::make_unique<QOpenGLFramebufferObject>(requested);
        output = std::make_unique<QOpenGLFramebufferObject>(requested);
        if (!horizontal->isValid() || !vertical->isValid() || !output->isValid()) return false;
        size = requested;
        auto* functions = context->functions();
        functions->glBindTexture(GL_TEXTURE_2D, texture);
        functions->glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, size.width(), size.height(), 0, GL_BGR, GL_UNSIGNED_BYTE, nullptr);
        return true;
    }

    void draw(QOpenGLShaderProgram& program, QOpenGLFramebufferObject& target) {
        const GLfloat vertices[] = {-1.0f, -1.0f, 1.0f, -1.0f, -1.0f, 1.0f, 1.0f, 1.0f};
        target.bind();
        auto* functions = context->functions();
        functions->glViewport(0, 0, size.width(), size.height());
        program.enableAttributeArray("position");
        program.setAttributeArray("position", GL_FLOAT, vertices, 2);
        functions->glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        program.disableAttributeArray("position");
        target.release();
    }
};

GpuBeautyProcessor::GpuBeautyProcessor(bool enabled) : state(std::make_unique<State>()) {
    if (!enabled) { state->error = QStringLiteral("已指定 CPU 兼容模式"); return; }
    if (!qGuiApp || QThread::currentThread() != qGuiApp->thread() || !QOpenGLContext::supportsThreadedOpenGL()) {
        state->error = QStringLiteral("当前平台不支持线程内 OpenGL"); return;
    }
    QOpenGLContext probe;
    QSurfaceFormat format;
    format.setRenderableType(QSurfaceFormat::OpenGL);
    format.setVersion(2, 1);
    probe.setFormat(format);
    if (!probe.create()) { state->error = QStringLiteral("OpenGL 驱动不可用"); return; }
    state->surface = new QOffscreenSurface(nullptr, qGuiApp);
    state->surface->setFormat(probe.format());
    state->surface->create();
}

GpuBeautyProcessor::~GpuBeautyProcessor() {
    release();
    if (state->surface) {
        if (state->surface->thread() == QThread::currentThread()) delete state->surface;
        else QMetaObject::invokeMethod(state->surface, &QObject::deleteLater, Qt::QueuedConnection);
    }
}

void GpuBeautyProcessor::release() {
    if (!state->context) return;
    const bool current = state->surface && state->context->makeCurrent(state->surface);
    state->warped.reset(); state->output.reset(); state->vertical.reset(); state->horizontal.reset();
    state->warpProgram.reset(); state->compositeProgram.reset(); state->smoothingProgram.reset();
    if (current && state->texture) state->context->functions()->glDeleteTextures(1, &state->texture);
    state->texture = 0;
    state->size = {};
    if (current) state->context->doneCurrent();
    state->context.reset();
}

bool GpuBeautyProcessor::failed() const { return !state->error.isEmpty(); }
QString GpuBeautyProcessor::description() const { return failed() ? state->error : state->renderer; }

bool GpuBeautyProcessor::process(cv::Mat& frame, const BeautySettings& requested, const FaceGeometry& face) {
    if (frame.empty() || frame.type() != CV_8UC3) return false;
    const auto settings = requested.normalized();
    if (!settings.active()) return true;
    if (!state->initialize()) { release(); return false; }
    auto* functions = state->context->functions();
    if (!state->resize(QSize(frame.cols, frame.rows))) {
        state->error = QStringLiteral("美颜帧缓冲不可用"); release(); return false;
    }
    const cv::Mat packed = frame.isContinuous() ? frame : frame.clone();
    functions->glDisable(GL_BLEND);
    functions->glDisable(GL_DEPTH_TEST);
    functions->glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    functions->glPixelStorei(GL_PACK_ALIGNMENT, 1);
    functions->glActiveTexture(GL_TEXTURE0);
    functions->glBindTexture(GL_TEXTURE_2D, state->texture);
    functions->glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, frame.cols, frame.rows, GL_BGR, GL_UNSIGNED_BYTE, packed.data);
    GLuint source = state->texture;
    if (settings.geometryActive() && face.usable()) {
        if (!state->warped) state->warped = std::make_unique<QOpenGLFramebufferObject>(state->size);
        if (!state->warped->isValid()) { state->error = QStringLiteral("轮廓帧缓冲不可用"); release(); return false; }
        functions->glBindTexture(GL_TEXTURE_2D, state->texture);
        auto& warp = *state->warpProgram;
        warp.bind();
        const auto pixels = [&](const cv::Point2f& point) { return QVector2D(point.x * frame.cols, point.y * frame.rows); };
        warp.setUniformValue("sourceTexture", 0);
        warp.setUniformValue("pixelSize", QVector2D(1.0f / frame.cols, 1.0f / frame.rows));
        warp.setUniformValue("faceCenter", pixels(face.center));
        warp.setUniformValue("faceWidth", face.faceWidth * frame.cols);
        warp.setUniformValue("slim", settings.slimFace / 100.0f);
        warp.setUniformValue("enlarge", settings.eyeEnlarge / 100.0f);
        for (int index = 0; index < 4; ++index) warp.setUniformValue(qPrintable(QString("cheeks[%1]").arg(index)), pixels(face.cheeks[index]));
        for (int index = 0; index < 2; ++index) {
            warp.setUniformValue(qPrintable(QString("eyes[%1]").arg(index)), pixels(face.eyes[index]));
            warp.setUniformValue(qPrintable(QString("eyeRadii[%1]").arg(index)), face.eyeRadii[index] * frame.cols);
        }
        state->draw(warp, *state->warped);
        warp.release(); source = state->warped->texture();
        functions->glBindTexture(GL_TEXTURE_2D, source);
    }
    auto& smooth = *state->smoothingProgram;
    smooth.bind();
    smooth.setUniformValue("sourceTexture", 0);
    const float radius = 1.0f + settings.smoothing / 50.0f;
    smooth.setUniformValue("direction", QVector2D(radius / frame.cols, 0.0f));
    state->draw(smooth, *state->horizontal);
    functions->glBindTexture(GL_TEXTURE_2D, state->horizontal->texture());
    smooth.setUniformValue("direction", QVector2D(0.0f, radius / frame.rows));
    state->draw(smooth, *state->vertical);
    smooth.release();
    auto& composite = *state->compositeProgram;
    composite.bind();
    functions->glBindTexture(GL_TEXTURE_2D, source);
    functions->glActiveTexture(GL_TEXTURE1);
    functions->glBindTexture(GL_TEXTURE_2D, state->vertical->texture());
    composite.setUniformValue("sourceTexture", 0);
    composite.setUniformValue("smoothTexture", 1);
    composite.setUniformValue("pixelSize", QVector2D(1.0f / frame.cols, 1.0f / frame.rows));
    composite.setUniformValue("smoothing", settings.smoothing / 100.0f);
    composite.setUniformValue("whitening", settings.whitening / 100.0f);
    composite.setUniformValue("rosy", settings.rosy / 100.0f);
    composite.setUniformValue("sharpen", settings.sharpen / 100.0f);
    composite.setUniformValue("filterKind", settings.filter);
    composite.setUniformValue("filterStrength", settings.filterStrength / 100.0f);
    state->draw(composite, *state->output);
    composite.release();
    cv::Mat result(frame.size(), CV_8UC3);
    state->output->bind();
    functions->glReadPixels(0, 0, frame.cols, frame.rows, GL_BGR, GL_UNSIGNED_BYTE, result.data);
    const GLenum error = functions->glGetError();
    state->output->release();
    functions->glActiveTexture(GL_TEXTURE0);
    state->context->doneCurrent();
    if (error != GL_NO_ERROR) { state->error = QStringLiteral("OpenGL 处理失败，已回退"); release(); return false; }
    result.copyTo(frame);
    return true;
}

void applyCustomBeautyCpu(cv::Mat& frame, const BeautySettings& requested) {
    if (frame.empty() || frame.type() != CV_8UC3) return;
    const auto settings = requested.normalized();
    if (!settings.colorActive()) return;
    cv::Mat softened;
    if (settings.smoothing) {
        cv::Mat small, filtered;
        const double scale = std::min(1.0, 640.0 / std::max(frame.cols, frame.rows));
        cv::resize(frame, small, cv::Size(std::max(1, int(frame.cols * scale)), std::max(1, int(frame.rows * scale))), 0, 0, cv::INTER_AREA);
        cv::bilateralFilter(small, filtered, 7, 25.0 + settings.smoothing * 0.3, 5.0);
        cv::resize(filtered, softened, frame.size(), 0, 0, cv::INTER_LINEAR);
    } else softened = frame;
    cv::Mat blurred;
    if (settings.sharpen) cv::GaussianBlur(frame, blurred, cv::Size(3, 3), 0.8);
    cv::Mat result(frame.size(), CV_8UC3);
    for (int row = 0; row < frame.rows; ++row) {
        const auto* original = frame.ptr<cv::Vec3b>(row);
        const auto* smooth = softened.ptr<cv::Vec3b>(row);
        auto* output = result.ptr<cv::Vec3b>(row);
        for (int column = 0; column < frame.cols; ++column) {
            const cv::Vec3f color = cv::Vec3f(original[column][2], original[column][1], original[column][0]) / 255.0f;
            const float chromaRed = color.dot(cv::Vec3f(0.5f, -0.418688f, -0.081312f)) + 0.5f;
            const float chromaBlue = color.dot(cv::Vec3f(-0.168736f, -0.331264f, 0.5f)) + 0.5f;
            const float luminance = color.dot(cv::Vec3f(0.299f, 0.587f, 0.114f));
            const float skin = smoothStep(0.49f, 0.55f, chromaRed) * (1.0f - smoothStep(0.72f, 0.82f, chromaRed))
                               * smoothStep(0.23f, 0.32f, chromaBlue) * (1.0f - smoothStep(0.52f, 0.59f, chromaBlue))
                               * smoothStep(0.04f, 0.12f, luminance);
            cv::Vec3f adjusted;
            for (int channel = 0; channel < 3; ++channel) {
                const int bgr = 2 - channel;
                float value = color[channel] + (smooth[column][bgr] / 255.0f - color[channel]) * settings.smoothing * 0.0085f * skin;
                value += (std::sqrt(std::max(0.0f, value)) - value) * settings.whitening * 0.004f * skin;
                value += cv::Vec3f(0.05f, -0.009f, 0.012f)[channel] * settings.rosy * 0.01f * skin;
                if (settings.sharpen) value += (color[channel] - blurred.at<cv::Vec3b>(row, column)[bgr] / 255.0f) * settings.sharpen * 0.0045f;
                adjusted[channel] = value;
            }
            cv::Vec3f filtered = adjusted;
            if (settings.filter == 1) filtered = adjusted.mul(cv::Vec3f(1.035f, 1.0f, 0.965f)) + cv::Vec3f::all(0.014f);
            if (settings.filter == 2) filtered = (adjusted - cv::Vec3f::all(0.5f)) * 1.025f + cv::Vec3f::all(0.5f) + cv::Vec3f(-0.012f, 0.002f, 0.018f);
            const float filteredLuma = adjusted.dot(cv::Vec3f(0.299f, 0.587f, 0.114f));
            if (settings.filter == 3) filtered = ((adjusted - cv::Vec3f::all(filteredLuma)) * 1.08f + cv::Vec3f::all(filteredLuma) - cv::Vec3f::all(0.5f)) * 1.04f + cv::Vec3f::all(0.5f);
            if (settings.filter == 4) filtered = (cv::Vec3f::all(filteredLuma) * 0.25f + adjusted * 0.75f).mul(cv::Vec3f(1.03f, 0.99f, 0.92f)) * 0.94f + cv::Vec3f::all(0.035f);
            adjusted += (filtered - adjusted) * (settings.filterStrength / 100.0f);
            for (int channel = 0; channel < 3; ++channel) output[column][2 - channel] = cv::saturate_cast<uchar>(adjusted[channel] * 255.0f);
        }
    }
    result.copyTo(frame);
}
