#include "beautysettingsdialog.h"
#include "desktopstyle.h"
#include <QComboBox>
#include <QGridLayout>
#include <QGuiApplication>
#include <QLabel>
#include <QPushButton>
#include <QScreen>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QSlider>
#include <QStyleHints>
#include <QVBoxLayout>

BeautySettingsDialog::BeautySettingsDialog(QWidget* parent) : QDialog(parent, Qt::Window)
{
    setWindowTitle("美颜与滤镜");
    setObjectName("beautySettingsDialog");
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(18,14,18,14);
    layout->setSpacing(12);
    auto* header = new QHBoxLayout;
    header->addWidget(DesktopStyle::label("总强度","heading",this));
    masterSlider = new QSlider(Qt::Horizontal,this);
    masterSlider->setObjectName("beautyMasterStrengthSlider");
    masterSlider->setAccessibleName("美颜总强度");
    masterSlider->setRange(0,100);
    masterSlider->setMinimumHeight(32);
    header->addWidget(masterSlider,1);
    masterLabel = DesktopStyle::label("","field",this);
    masterLabel->setMinimumWidth(52);
    masterLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    header->addWidget(masterLabel);
    layout->addLayout(header);
    connect(masterSlider, &QSlider::valueChanged, this, [this](int strength) {
        setMasterStrength(strength);
        emit masterStrengthChanged(strength);
    });
    auto* description = DesktopStyle::label("效果同步到摄像头画面和本机录制，共享时暂停。关闭面板会保留效果。","hint",this);
    description->setWordWrap(true);
    layout->addWidget(description);

    auto* scroll = new QScrollArea(this);
    scroll->setObjectName("beautyParametersScroll");
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidgetResizable(true);
    scroll->setMinimumHeight(160);
    auto* parameters = new QWidget;
    parameters->setObjectName("beautyParameters");
    auto* form = new QGridLayout(parameters);
    form->setContentsMargins(12,10,12,10);
    form->setHorizontalSpacing(12);
    form->setVerticalSpacing(4);
    form->setColumnStretch(1,1);
    int row = 0;
    auto section = [&](const QString& title) {
        auto* heading = DesktopStyle::label(title,"field",parameters);
        if (row) heading->setContentsMargins(0,8,0,0);
        form->addWidget(heading,row++,0,1,3);
    };
    const QStringList names{"磨皮","肤色提亮","红润","清晰度","自然瘦脸","大眼","滤镜强度"};
    const QStringList identifiers{"smoothingSlider","whiteningSlider","rosySlider","sharpenSlider","slimFaceSlider","eyeEnlargeSlider","filterStrengthSlider"};
    auto addLevel = [&](int index) {
        auto* slider = new QSlider(Qt::Horizontal,parameters);
        sliders[index] = slider;
        slider->setObjectName(identifiers[index]);
        slider->setAccessibleName(names[index]);
        slider->setRange(0,100);
        slider->setMinimumHeight(30);
        auto* caption = new QLabel(names[index],parameters);
        caption->setBuddy(slider);
        auto* value = DesktopStyle::label("0","secondary",parameters);
        value->setMinimumWidth(32);
        value->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        form->addWidget(caption,row,0);
        form->addWidget(slider,row,1);
        form->addWidget(value,row,2);
        ++row;
        connect(slider, &QSlider::valueChanged, value, [value](int strength) { value->setText(QString::number(strength)); });
        connect(slider, &QSlider::valueChanged, this, [this] { if (!updating) emit settingsChanged(); });
    };
    section("肤质");
    for (int index = 0; index < 4; ++index) addLevel(index);
    section("轮廓 · 仅单人正脸");
    addLevel(4);
    addLevel(5);
    faceStatus = DesktopStyle::label("多人或未识别到正脸时自动暂停。","hint",parameters);
    faceStatus->setObjectName("faceTrackingStatus");
    faceStatus->setWordWrap(true);
    form->addWidget(faceStatus,row++,0,1,3);
    section("滤镜");
    filterSelector = new QComboBox(parameters);
    filterSelector->setObjectName("beautyFilterSelector");
    filterSelector->setAccessibleName("色彩风格");
    filterSelector->setMinimumHeight(32);
    filterSelector->addItems({"原色（无滤镜）","暖调奶油","清透冷调","通透质感","复古胶片"});
    form->addWidget(new QLabel("色彩风格",parameters),row,0);
    form->addWidget(filterSelector,row++,1,1,2);
    addLevel(6);
    connect(filterSelector, &QComboBox::currentIndexChanged, this, [this] { if (!updating) emit settingsChanged(); });
    form->setRowStretch(row,1);
    scroll->setWidget(parameters);
    layout->addWidget(scroll,1);
    auto* actions = new QHBoxLayout;
    auto* reset = DesktopStyle::button("恢复自然参数","resetBeautyButton","outline",this);
    auto* disable = DesktopStyle::button("关闭美颜","disableBeautyButton","danger",this);
    reset->setAutoDefault(false);
    disable->setAutoDefault(false);
    actions->addWidget(reset);
    actions->addStretch();
    actions->addWidget(disable);
    layout->addLayout(actions);
    connect(reset, &QPushButton::clicked, this, [this] { setSettings(BeautySettings::preset(1,100)); emit settingsChanged(); });
    connect(disable, &QPushButton::clicked, this, &BeautySettingsDialog::disableRequested);
    setSettings(BeautySettings::preset(1,100));
    setMasterStrength(60);
    auto applyTheme = [this] {
        DesktopStyle::apply(this);
        const auto theme = DesktopStyle::colors();
        setStyleSheet(styleSheet() + QStringLiteral(R"(
            QDialog#beautySettingsDialog { background:%1; }
            QScrollArea#beautyParametersScroll, QWidget#beautyParameters { background:%2; border-radius:10px; }
            QSlider::groove:horizontal { height:6px; background:%3; border-radius:3px; }
            QSlider::sub-page:horizontal { background:%4; border-radius:3px; }
            QSlider::handle:horizontal { width:16px; margin:-7px 0; background:%4; border:2px solid %2; border-radius:10px; }
            QSlider::handle:horizontal:focus { border-color:%5; }
            QSlider::handle:horizontal:pressed { background:%5; }
        )").arg(theme.canvas.name(), theme.surface.name(), theme.tint(20).name(), theme.accent.name(), theme.text.name()));
    };
    applyTheme();
    connect(QGuiApplication::styleHints(), &QStyleHints::colorSchemeChanged, this, applyTheme);
    ensurePolished();
    setMinimumWidth(340);
    const auto available = screen()->availableGeometry().size() - QSize(40,80);
    resize(QSize(412,parameters->sizeHint().height() + 176).boundedTo(available));
}

void BeautySettingsDialog::setSettings(const BeautySettings& requested)
{
    updating = true;
    const auto values = requested.normalized();
    const std::array<int, 7> levels = {values.smoothing, values.whitening, values.rosy, values.sharpen, values.slimFace, values.eyeEnlarge, values.filterStrength};
    for (int index = 0; index < int(sliders.size()); ++index) sliders[index]->setValue(levels[index]);
    filterSelector->setCurrentIndex(values.filter);
    updating = false;
}

BeautySettings BeautySettingsDialog::settings() const
{
    return {sliders[0]->value(), sliders[1]->value(), sliders[2]->value(), sliders[3]->value(), filterSelector->currentIndex(), sliders[6]->value(), sliders[4]->value(), sliders[5]->value()};
}

void BeautySettingsDialog::setFaceStatus(const QString& status) { faceStatus->setText(status); }

void BeautySettingsDialog::setMasterStrength(int strength)
{
    const int bounded = std::clamp(strength, 0, 100);
    const QSignalBlocker blocked(masterSlider);
    masterSlider->setValue(bounded);
    masterLabel->setText(QStringLiteral("%1%").arg(bounded));
}
