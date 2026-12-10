#include "beautysettingsdialog.h"
#include <QComboBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QSlider>
#include <QSignalBlocker>
#include <QVBoxLayout>
#include <QScrollArea>
#include <QScreen>
#include <QGuiApplication>

BeautySettingsDialog::BeautySettingsDialog(QWidget* parent) : QDialog(parent, Qt::Window)
{
    setWindowTitle(QStringLiteral("美颜与滤镜"));
    setObjectName("beautySettingsDialog");
    setStyleSheet(R"(
        QDialog { background:#f5f7fc; color:#202b43; }
        QLabel { color:#202b43; background:transparent; }
        QComboBox { background:white; color:#202b43; padding:7px; border:1px solid #aebad0; border-radius:6px; }
        QComboBox QAbstractItemView { background:white; color:#202b43; selection-background-color:#dce8ff; selection-color:#14274a; }
        QSlider::groove:horizontal { height:6px; background:#d3dcec; border-radius:3px; }
        QSlider::sub-page:horizontal { background:#4778e8; border-radius:3px; }
        QSlider::handle:horizontal { width:16px; margin:-5px 0; background:#4778e8; border:2px solid white; border-radius:9px; }
        QPushButton { background:white; color:#244b91; border:1px solid #b8c8e3; border-radius:6px; padding:8px 12px; }
        QPushButton:hover { background:#e8effe; }
    )");
    setMinimumWidth(420);
    resize(460, 440);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(24, 20, 24, 20);
    layout->setSpacing(16);
    auto* title = new QLabel(QStringLiteral("保留细节，自然上镜"), this);
    title->setStyleSheet("font-size:18px;font-weight:600;");
    layout->addWidget(title);
    auto* description = new QLabel(QStringLiteral("修改参数即启用自定义美颜；仅处理摄像头，屏幕共享不加滤镜。GPU 不可用时自动兼容处理。"), this);
    description->setWordWrap(true);
    layout->addWidget(description);
    auto* form = new QFormLayout;
    form->setVerticalSpacing(16);
    masterSlider = new QSlider(Qt::Horizontal, this);
    masterSlider->setObjectName("beautyMasterStrengthSlider");
    masterSlider->setRange(0, 100);
    form->addRow(QStringLiteral("总强度"), masterSlider);
    connect(masterSlider, &QSlider::valueChanged, this, [this](int strength) {
        setMasterStrength(strength);
        emit masterStrengthChanged(strength);
    });
    const QStringList names = {QStringLiteral("磨皮"), QStringLiteral("肤色提亮"), QStringLiteral("红润"), QStringLiteral("清晰度"), QStringLiteral("自然瘦脸"), QStringLiteral("大眼"), QStringLiteral("滤镜强度")};
    const QStringList identifiers = {"smoothingSlider", "whiteningSlider", "rosySlider", "sharpenSlider", "slimFaceSlider", "eyeEnlargeSlider", "filterStrengthSlider"};
    for (int index = 0; index < int(sliders.size()); ++index) {
        auto* row = new QWidget(this);
        auto* rowLayout = new QHBoxLayout(row);
        rowLayout->setContentsMargins(0, 0, 0, 0);
        auto* slider = new QSlider(Qt::Horizontal, row);
        sliders[index] = slider;
        slider->setObjectName(identifiers[index]);
        slider->setRange(0, 100);
        auto* value = new QLabel("0", row);
        value->setMinimumWidth(28);
        value->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        rowLayout->addWidget(slider, 1);
        rowLayout->addWidget(value);
        form->addRow(names[index], row);
        connect(slider, &QSlider::valueChanged, value, [value](int strength) { value->setText(QString::number(strength)); });
        connect(slider, &QSlider::valueChanged, this, [this] { if (!updating) emit settingsChanged(); });
    }
    filterSelector = new QComboBox(this);
    filterSelector->setObjectName("beautyFilterSelector");
    filterSelector->addItems({QStringLiteral("原色（无滤镜）"), QStringLiteral("暖调奶油"), QStringLiteral("清透冷调"), QStringLiteral("通透质感"), QStringLiteral("复古胶片")});
    form->insertRow(7, QStringLiteral("色彩风格"), filterSelector);
    connect(filterSelector, &QComboBox::currentIndexChanged, this, [this] { if (!updating) emit settingsChanged(); });
    auto* parameters = new QWidget(this);
    parameters->setLayout(form);
    auto* scroll = new QScrollArea(this);
    scroll->setObjectName("beautyParametersScroll");
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidgetResizable(true);
    scroll->setMinimumHeight(140);
    scroll->setMaximumHeight(440);
    scroll->setWidget(parameters);
    layout->addWidget(scroll, 1);
    masterLabel = new QLabel(this);
    masterLabel->setWordWrap(true);
    layout->addWidget(masterLabel);
    faceStatus = new QLabel(QStringLiteral("轮廓效果：未启用（仅单人正脸；多人、丢脸时自动暂停）"), this);
    faceStatus->setObjectName("faceTrackingStatus");
    faceStatus->setWordWrap(true);
    layout->addWidget(faceStatus);
    auto* actions = new QHBoxLayout;
    auto* reset = new QPushButton(QStringLiteral("恢复自然参数"), this);
    auto* disable = new QPushButton(QStringLiteral("关闭美颜"), this);
    reset->setObjectName("resetBeautyButton");
    disable->setObjectName("disableBeautyButton");
    actions->addWidget(reset);
    actions->addStretch();
    actions->addWidget(disable);
    layout->addLayout(actions);
    connect(reset, &QPushButton::clicked, this, [this] { setSettings(BeautySettings::preset(1, 100)); emit settingsChanged(); });
    connect(disable, &QPushButton::clicked, this, &BeautySettingsDialog::disableRequested);
    setSettings(BeautySettings::preset(1, 100));
    setMasterStrength(60);
    ensurePolished();
    layout->activate();
    const int contentHeight = layout->hasHeightForWidth() ? layout->totalHeightForWidth(460) : layout->sizeHint().height();
    const int available = QGuiApplication::primaryScreen() ? QGuiApplication::primaryScreen()->availableGeometry().height() - 80 : 800;
    resize(460, std::min(std::max(contentHeight, minimumSizeHint().height()) + 12, std::max(available, minimumSizeHint().height())));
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
    masterLabel->setText(QStringLiteral("当前总强度 %1% · 与会议底部强度条同步；关闭窗口不清除参数。效果会同步发送与本地录制。").arg(bounded));
}
