#pragma once

#include <algorithm>

struct BeautySettings {
    int smoothing = 0;
    int whitening = 0;
    int rosy = 0;
    int sharpen = 0;
    int filter = 0;
    int filterStrength = 50;
    int slimFace = 0;
    int eyeEnlarge = 0;

    BeautySettings normalized() const {
        return {std::clamp(smoothing, 0, 100), std::clamp(whitening, 0, 100),
                std::clamp(rosy, 0, 100), std::clamp(sharpen, 0, 100),
                std::clamp(filter, 0, 4), std::clamp(filterStrength, 0, 100), std::clamp(slimFace, 0, 100), std::clamp(eyeEnlarge, 0, 100)};
    }
    BeautySettings scaled(int strength) const {
        auto settings = normalized();
        const int master = std::clamp(strength, 0, 100);
        settings.smoothing = settings.smoothing * master / 100;
        settings.whitening = settings.whitening * master / 100;
        settings.rosy = settings.rosy * master / 100;
        settings.sharpen = settings.sharpen * master / 100;
        settings.filterStrength = settings.filterStrength * master / 100;
        settings.slimFace = settings.slimFace * master / 100;
        settings.eyeEnlarge = settings.eyeEnlarge * master / 100;
        return settings;
    }
    bool colorActive() const {
        const auto settings = normalized();
        return settings.smoothing || settings.whitening || settings.rosy || settings.sharpen
               || (settings.filter && settings.filterStrength);
    }
    bool geometryActive() const { return slimFace > 0 || eyeEnlarge > 0; }
    bool active() const { return colorActive() || geometryActive(); }
    static BeautySettings preset(int style, int strength) {
        BeautySettings settings;
        switch (style) {
        case 1: settings = {35, 12, 8, 12, 0, 50}; break;
        case 2: settings = {18, 6, 0, 35, 0, 50}; break;
        case 3: settings = {50, 18, 12, 5, 0, 50}; break;
        case 4: settings = {80, 12, 5, 8, 0, 50}; break;
        case 6: settings = {70, 10, 5, 12, 0, 50}; break;
        default: break;
        }
        return settings.scaled(strength);
    }
};
