#pragma once

#include "beautysettings.h"
#include <QDialog>
#include <array>

class QComboBox;
class QLabel;
class QSlider;

class BeautySettingsDialog : public QDialog {
    Q_OBJECT
public:
    explicit BeautySettingsDialog(QWidget* parent = nullptr);
    void setSettings(const BeautySettings& settings);
    void setMasterStrength(int strength);
    BeautySettings settings() const;
    void setFaceStatus(const QString& status);
signals:
    void settingsChanged();
    void masterStrengthChanged(int strength);
    void disableRequested();
private:
    std::array<QSlider*, 7> sliders{};
    QComboBox* filterSelector = nullptr;
    QLabel* masterLabel = nullptr;
    QSlider* masterSlider = nullptr;
    QLabel* faceStatus = nullptr;
    bool updating = false;
};
