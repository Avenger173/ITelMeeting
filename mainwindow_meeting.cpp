#include "mainwindow.h"
#include "avatarstore.h"
#include "desktopstyle.h"
#include "ui_mainwindow.h"

#include <QAbstractTextDocumentLayout>
#include <QActionGroup>
#include <QApplication>
#include <QDesktopServices>
#include <QDir>
#include <QHBoxLayout>
#include <QMenu>
#include <QScreen>
#include <QScopedValueRollback>
#include <QShortcut>
#include <QStyleHints>
#include <QTabBar>
#include <QTextDocument>
#include <algorithm>

namespace {
using DesktopStyle::Symbol;

void setIcon(QAbstractButton* button, Symbol symbol, const QColor& color = QColor("#F1F5F6"))
{
    button->setIcon(DesktopStyle::icon(symbol, color));
}

void setupDeviceMenu(QMenu* menu, QComboBox* selector)
{
    auto* group = new QActionGroup(menu);
    group->setExclusive(true);
    QAction* first = menu->actions().value(0);
    for (int index = 0; index < selector->count(); ++index) {
        const auto name = selector->itemText(index);
        auto* action = new QAction(menu->fontMetrics().elidedText(name, Qt::ElideRight, 340).replace("&","&&"), group);
        action->setToolTip(name);
        action->setCheckable(true);
        action->setChecked(selector->currentIndex() == index);
        menu->insertAction(first, action);
        QObject::connect(action, &QAction::triggered, selector, [selector, index] { selector->setCurrentIndex(index); });
    }
    if (!selector->count()) {
        auto* empty = new QAction("未检测到设备", menu);
        empty->setEnabled(false);
        menu->insertAction(first, empty);
    }
    auto* hint = new QAction("采集期间无法切换设备", menu);
    hint->setEnabled(false);
    menu->insertAction(first, hint);
    menu->insertSeparator(first);
    QObject::connect(menu, &QMenu::aboutToShow, menu, [group, selector, hint] {
        group->setEnabled(selector->isEnabled());
        hint->setVisible(!selector->isEnabled());
    });
}
}

void MainWindow::setupMeetingSurface()
{
    ui->mainVerticalLayout->setStretch(1, 1);
    ui->centralwidget->installEventFilter(this);
    ui->centralwidget->setMinimumWidth(320);
    ui->auxiliaryControls->hide();
    ui->meetingStatsLabel->setWordWrap(true);
    ui->meetingStatsLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    ui->whiteboardCanvasLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
    ui->whiteboardCanvasLabel->setMinimumHeight(90);
    ui->whiteboardColorCombo->setAccessibleName("画笔颜色");
    ui->whiteboardWidthSpin->setAccessibleName("画笔粗细");
    ui->whiteboardWidthSpin->setSuffix(" px");
    ui->whiteboardClearButton->setProperty("role","danger");
    ui->whiteboardTabLayout->setStretch(2,1);
    ui->roomUserList->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    ui->roomUserList->setTextElideMode(Qt::ElideRight);
    ui->roomUserList->setAccessibleName("参会成员，双击聚焦，右键管理");
    ui->roomTabWidget->setCurrentWidget(ui->chatTab);
    ui->roomTabWidget->setDocumentMode(true);
    ui->roomTabWidget->tabBar()->setExpanding(true);
    ui->roomTabWidget->tabBar()->setUsesScrollButtons(true);
    ui->roomTabWidget->setTabToolTip(ui->roomTabWidget->indexOf(ui->eventTab), "连接详情与会议事件");
    roomDock->setAllowedAreas(Qt::RightDockWidgetArea);
    roomDock->setFeatures(QDockWidget::DockWidgetClosable | QDockWidget::DockWidgetFloatable | QDockWidget::DockWidgetMovable);
    roomDock->setMinimumWidth(316);
    roomDock->setMaximumWidth(480);
    auto* dockTitle = new QFrame(roomDock);
    dockTitle->setObjectName("collaborationHeader");
    auto* dockActions = new QHBoxLayout(dockTitle);
    dockActions->setContentsMargins(14,4,8,2);
    dockActions->setSpacing(4);
    dockActions->addWidget(DesktopStyle::label("会议协作","field",dockTitle),1);
    auto* detach = DesktopStyle::button("独立窗口","detachPanel","link",dockTitle);
    auto* close = DesktopStyle::button("","closePanel","icon",dockTitle);
    close->setToolTip("收起协作面板");
    close->setAccessibleName(close->toolTip());
    dockActions->addWidget(detach);
    dockActions->addWidget(close);
    roomDock->setTitleBarWidget(dockTitle);
    connect(close, &QPushButton::clicked, roomDock, &QDockWidget::hide);
    connect(detach, &QPushButton::clicked, this, [this] {
        roomDock->setFloating(!roomDock->isFloating());
        updateRoomDockPresentation();
    });
    roomDock->hide();
    connect(roomDock, &QDockWidget::visibilityChanged, this, &MainWindow::updateRoomPanelToggleText);
    connect(roomDock, &QDockWidget::topLevelChanged, this, [this,detach](bool floating) {
        detach->setText(floating ? "停靠到右侧" : "独立窗口");
        if (!changingDock) automaticFloat = false;
    });
    connect(ui->roomTabWidget, &QTabWidget::currentChanged, this, [this] {
        updateRoomPanelToggleText();
        updateRoomDockPresentation();
    });
    connect(ui->roomPanelToggleButton, &QToolButton::clicked, this, [this] {
        if (roomDock->isVisible()) roomDock->hide();
        else openPanel(ui->roomTabWidget->currentWidget());
    });

    chatMessageLog->setPlaceholderText("暂无公开消息");
    chatInputEdit->setAccessibleName("聊天输入，@AI 仅向私人助手提问");
    chatInputEdit->setTabChangesFocus(true);
    sendChatButton->setProperty("role", "primary");
    ui->destinationLabel->setProperty("role", "hint");
    ui->chatTabLayout->setStretch(ui->chatTabLayout->indexOf(chatMessageLog),1);
    connect(chatInputEdit, &QTextEdit::textChanged, this, &MainWindow::updateChatComposer);
    connect(chatInputEdit->document()->documentLayout(), &QAbstractTextDocumentLayout::documentSizeChanged,
            this, &MainWindow::updateChatComposer);
    connect(ui->backHomeButton, &QToolButton::clicked, this, &MainWindow::homeRequested);
    connect(ui->meetingCopyButton, &QToolButton::clicked, this, [this] {
        emit copyInvitationRequested();
        showMeetingNotice("已复制会议邀请链接");
    });
    connect(ui->meetingArchiveButton, &QToolButton::clicked, this, &MainWindow::showArchiveRequested);
    connect(new QShortcut(QKeySequence("Alt+Home"), this), &QShortcut::activated, this, &MainWindow::homeRequested);
    ui->backHomeButton->setToolTip("返回工作台，不离开会议 (Alt+Home)");
    ui->meetingCopyButton->setToolTip("复制会议邀请链接");
    ui->meetingArchiveButton->setToolTip("打开会议记录");
    ui->askAiButton->setText("会议助手");
    ui->askAiButton->setAccessibleName("打开私人会议助手");
    ui->returnGridButton->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    ui->fullScreenButton->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    ui->previewButton->setToolButtonStyle(Qt::ToolButtonTextOnly);
    connect(ui->returnGridButton, &QToolButton::clicked, this, &MainWindow::returnToGrid);
    connect(ui->fullScreenButton, &QToolButton::clicked, this, [this] { setFocusFullScreen(!focusPreviewFullScreen); });
    connect(ui->previewButton, &QToolButton::clicked, this, [this] {
        previewEnabled = !previewEnabled;
        placePreview();
    });
    connect(new QShortcut(QKeySequence(Qt::Key_Escape), this), &QShortcut::activated, this, [this] {
        if (focusPreviewFullScreen) setFocusFullScreen(false);
        else if (focusMode) returnToGrid();
    });
    setupDeviceMenu(microphoneMenu, ui->audioDevicecomboBox);
    setupDeviceMenu(cameraMenu, ui->cameraDevicecomboBox);
    connect(ui->microphoneButton, &QToolButton::clicked, selfMicToggleAction, &QAction::trigger);
    connect(ui->cameraButton, &QToolButton::clicked, selfCamToggleAction, &QAction::trigger);
    connect(ui->shareButton, &QToolButton::clicked, selfShareToggleAction, &QAction::trigger);
    auto togglePage = [this](QWidget* page) {
        if (roomDock->isVisible() && ui->roomTabWidget->currentWidget() == page) roomDock->hide();
        else openPanel(page);
    };
    connect(ui->chatButton, &QToolButton::clicked, this, [this, togglePage] { togglePage(ui->chatTab); });
    connect(ui->membersButton, &QToolButton::clicked, this, [this, togglePage] { togglePage(ui->memberTab); });
    ui->chatButton->setCheckable(true);
    ui->membersButton->setCheckable(true);
    ui->startMeetingButton->setToolTip("开启本机麦克风和摄像头，向本场会议发布音视频");
    ui->startReceiveButton->setToolTip("离开本场会议，保持账号登录");
    ui->deviceMenuButton->setToolTip("选择设备、设置麦克风降噪、虚拟背景或本机检测");
    ui->beautyMenuButton->menu()->setTitle("美颜与滤镜");
    auto* more = ui->moreMenuButton->menu();
    more->addMenu(ui->deviceMenuButton->menu());
    more->addMenu(ui->beautyMenuButton->menu());
    more->addSeparator();
    more->addAction("拍照", this, &MainWindow::on_captureImageButton_clicked);
    recordAction = more->addAction("本机录制", this, &MainWindow::on_startRecordButton_clicked);
    more->addSeparator();
    more->addAction("复制会议邀请", ui->meetingCopyButton, &QToolButton::click);
    more->addAction("会议记录", this, &MainWindow::showArchiveRequested);
    more->addAction("返回工作台", this, &MainWindow::homeRequested);
    for (auto* button : ui->bottomControlFrame->findChildren<QToolButton*>()) {
        button->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
        button->setIconSize(QSize(22,22));
        button->setMinimumSize(52,52);
    }
    for (auto* button : ui->centralwidget->findChildren<QAbstractButton*>()) {
        button->setCursor(Qt::PointingHandCursor);
        button->setFocusPolicy(Qt::StrongFocus);
        if (button->minimumHeight() == 0) button->setMinimumHeight(34);
    }
    ui->startMeetingButton->setMinimumHeight(44);
    ui->startReceiveButton->setMinimumHeight(44);
    meetingNotice = new QFrame(ui->centralwidget);
    meetingNotice->setObjectName("meetingNotice");
    auto* noticeRow = new QHBoxLayout(meetingNotice);
    noticeRow->setContentsMargins(12,2,6,2);
    noticeRow->setSpacing(6);
    noticeText = new QLabel(meetingNotice);
    noticeText->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    noticeText->setTextFormat(Qt::PlainText);
    noticeFolder = DesktopStyle::button("打开文件夹","noticeFolder","link",meetingNotice);
    auto* dismiss = DesktopStyle::button({},"dismissNotice","icon",meetingNotice);
    dismiss->setAccessibleName("关闭提示");
    dismiss->setToolTip("关闭提示");
    setIcon(dismiss,Symbol::Clear);
    noticeRow->addWidget(noticeText,1);
    noticeRow->addWidget(noticeFolder);
    noticeRow->addWidget(dismiss);
    connect(dismiss,&QPushButton::clicked,meetingNotice,&QWidget::hide);
    connect(noticeFolder,&QPushButton::clicked,this,[this] {
        if (noticeDirectory.isEmpty()) return;
        if (!QDesktopServices::openUrl(QUrl::fromLocalFile(noticeDirectory)))
            DesktopStyle::warning(this,"无法打开文件夹","请检查目录是否存在，或手动打开：\n"+QDir::toNativeSeparators(noticeDirectory));
    });
    meetingNotice->hide();
    ui->mainVerticalLayout->insertWidget(1, meetingNotice);
    noticeTimer = new QTimer(this);
    noticeTimer->setSingleShot(true);
    connect(noticeTimer, &QTimer::timeout, meetingNotice, &QWidget::hide);
    surfaceReady = true;
    applyMeetingStyle();
    connect(QGuiApplication::styleHints(), &QStyleHints::colorSchemeChanged, this, &MainWindow::applyMeetingStyle);
    resize(QSize(1200,720).boundedTo(screen()->availableGeometry().size()-QSize(32,76)));
    setMinimumSize(480,340);
    applyResponsiveLayout();
}

void MainWindow::applyMeetingStyle()
{
    using DesktopStyle::bodySize;
    const auto theme = DesktopStyle::colors();
    DesktopStyle::apply(roomDock);
    roomDock->setStyleSheet(roomDock->styleSheet() + QStringLiteral(R"(
        QDockWidget, QFrame#collaborationHeader, QWidget#dockWidgetContents, QTabWidget::pane, QTabBar { background:%1; color:%2; border:none; }
        QTabBar::tab { color:%3; background:%1; padding:10px 5px; border-bottom:2px solid transparent; }
        QTabBar::tab:selected { color:%4; border-bottom:2px solid %4; font-weight:600; }
        QTabBar::tab:hover, QListWidget::item:hover { background:%5; }
        QTextEdit, QPlainTextEdit, QListWidget { background:%1; color:%2; border:none; padding:4px;
            selection-background-color:%4; selection-color:%1; placeholder-text-color:%3; }
        QTextEdit#chatInputEdit { border:1px solid %3; border-radius:8px; padding:5px; }
        QTextEdit#chatInputEdit:focus { border:2px solid %4; padding:4px; }
        QListWidget::item { padding:2px 42px 2px 6px; border-radius:8px; }
        QListWidget::item:selected { background:%5; color:%2; border-left:2px solid %4; }
        QLabel#whiteboardCanvasLabel { background:white; border:1px solid %3; }
        QToolButton { color:%4; padding:5px; }
        QToolButton:checked { background:%4; color:%1; }
        QToolButton:disabled { color:%3; }
        QToolButton, QPushButton { min-height:22px; }
        QPushButton#whiteboardUndoButton, QPushButton#whiteboardClearButton { padding:4px 6px; }
        QComboBox, QSpinBox { min-height:30px; }
    )").arg(theme.surface.name(), theme.text.name(), theme.secondary.name(), theme.accent.name(), theme.tint(12).name()));
    setIcon(roomDock->findChild<QPushButton*>("closePanel"), Symbol::Clear, theme.secondary);
    const QString bar = QStringLiteral(R"(
        QFrame { border:0; background:#1E262D; color:#F1F5F6; }
        QWidget { font-size:%1px; font-family:"Microsoft YaHei UI"; }
        QLabel { background:transparent; color:#B5C5CE; }
        QLabel#meetingCodeLabel { color:#F1F5F6; font-weight:600; font-size:%2px; }
        QLabel#transcriptBadgeLabel, QLabel#shareBadgeLabel { color:#67DDCA; }
        QLabel#recordBadgeLabel { color:#FF949D; font-weight:600; }
        QPushButton, QToolButton { background:transparent; color:#F1F5F6; border:2px solid transparent;
            padding:3px 6px; border-radius:8px; }
        QPushButton:hover, QToolButton:hover { background:#303F48; }
        QPushButton:pressed, QToolButton:pressed, QToolButton:checked { background:#344D52; color:#A0F8E9; }
        QToolButton::menu-indicator { image:none; }
        QPushButton#startMeetingButton { padding:6px 14px; background:#67DDCA; color:#13181D; font-weight:600; }
        QPushButton#startMeetingButton:hover { background:#9CF2E4; }
        QPushButton#startReceiveButton { background:#412C33; color:#FFABB1; padding:6px 12px; }
        QPushButton#startReceiveButton:hover { background:#65343F; color:white; }
        QPushButton#askAiButton { color:#67DDCA; }
        QPushButton:disabled, QToolButton:disabled, QPushButton#startMeetingButton:disabled { color:#B5C5CE; background:#28333B; }
        QToolButton:focus, QPushButton:focus, QPushButton#startMeetingButton:focus, QPushButton#startReceiveButton:focus { border-color:#F1F5F6; }
    )").arg(bodySize()).arg(bodySize()+2);
    for (auto* strip : {ui->topBarFrame,ui->bottomControlFrame,ui->focusBarFrame}) strip->setStyleSheet(bar);
    ui->remoteStageFrame->setStyleSheet("QFrame#remoteStageFrame { background:#13181D; border:0; }");
    for (auto* menu : {ui->deviceMenuButton->menu(), ui->beautyMenuButton->menu(), ui->moreMenuButton->menu()})
        DesktopStyle::styleMenu(menu);
    meetingNotice->setStyleSheet(QStringLiteral(R"(
        QFrame#meetingNotice { background:#263840; }
        QLabel, QPushButton { color:#F1F5F6; font-size:%1px; }
        QPushButton { background:transparent; border:2px solid transparent; border-radius:8px; }
        QPushButton#noticeFolder { padding:0 8px; color:#A0F8E9; }
        QPushButton:hover { background:#344D52; }
        QPushButton:focus { border-color:#F1F5F6; }
    )").arg(bodySize()));
    setIcon(ui->backHomeButton, Symbol::Home);
    setIcon(ui->meetingCopyButton, Symbol::Copy);
    setIcon(ui->meetingArchiveButton, Symbol::History);
    setIcon(ui->roomPanelToggleButton, Symbol::Panel);
    setIcon(ui->askAiButton, Symbol::Assistant, QColor("#67DDCA"));
    setIcon(ui->returnGridButton, Symbol::Grid);
    setIcon(ui->deviceMenuButton, Symbol::Sliders);
    setIcon(ui->chatButton, Symbol::Chat);
    setIcon(ui->membersButton, Symbol::People);
    setIcon(ui->beautyMenuButton, Symbol::Effects);
    setIcon(ui->moreMenuButton, Symbol::More);
    setIcon(ui->startReceiveButton, Symbol::Leave, QColor("#FFABB1"));
    updateChatComposer();
    updatePrimaryActionTexts();
}

void MainWindow::updateChatComposer()
{
    const bool privateQuestion = chatInputEdit->toPlainText().trimmed().startsWith("@AI", Qt::CaseInsensitive);
    ui->destinationLabel->setText(privateQuestion ? "仅发给会议助手" : "发给全体成员");
    sendChatButton->setText(privateQuestion ? "私下提问" : "发送");
    const int line = chatInputEdit->fontMetrics().lineSpacing();
    const int text = qCeil(chatInputEdit->document()->size().height());
    chatInputEdit->setFixedHeight(qBound(line*2+8, text, line*5+8)+14);
}

void MainWindow::showMeetingNotice(const QString& text, const QString& folder)
{
    if (!meetingNotice || !isVisible() || meetingStopped) return;
    noticeDirectory = folder;
    noticeFolder->setVisible(!folder.isEmpty());
    noticeText->setAccessibleName(text);
    noticeText->setToolTip(Qt::convertFromPlainText(text));
    meetingNotice->show();
    updateNoticeText();
    noticeTimer->start(folder.isEmpty() ? 5000 : 12000);
}

void MainWindow::updateNoticeText()
{
    if (!meetingNotice->isVisible()) return;
    const int available = ui->centralwidget->width()-72-(noticeFolder->isVisible() ? noticeFolder->sizeHint().width()+6 : 0);
    noticeText->setText(noticeText->fontMetrics().elidedText(noticeText->accessibleName(),Qt::ElideRight,qMax(0,available)));
}

bool MainWindow::isCompactMeetingLayout() const { return ui->centralwidget->width() < 880; }
bool MainWindow::isUltraCompactMeetingLayout() const { return ui->centralwidget->width() < 640; }

void MainWindow::updateMeetingHeaderUi()
{
    if (!surfaceReady) return;
    const int available = ui->centralwidget->width();
    const bool narrow = available < DesktopStyle::bodySize()*48;
    const bool minimal = available < DesktopStyle::bodySize()*38;
    ui->meetingCodeLabel->setText(roomId.isEmpty() ? "智能组会" : roomId);
    ui->meetingCodeLabel->setToolTip("会议码：" + roomId);
    ui->signalBadgeLabel->setText(!signalConnected ? "连接中断" : isPublishing ? "已发布" :
                                  videoWorker || startingMedia ? "正在发布" : "仅观看");
    ui->signalBadgeLabel->setVisible(!minimal || !signalConnected || !isPublishing);
    ui->recordBadgeLabel->setVisible(isRecording);
    ui->shareBadgeLabel->setVisible(localScreenShareOn);
    ui->shareBadgeLabel->setText(shareUnavailable ? "共享暂停" : shareSourcePending ? "切换中" : "共享中");
    ui->shareBadgeLabel->setToolTip(shareUnavailable ? "请在“更多”中重新选择共享内容" : Qt::convertFromPlainText(shareSourceName));
    ui->transcriptBadgeLabel->setVisible(sharedRecorderState != "off");
    ui->transcriptBadgeLabel->setText(sharedRecorderState == "receiving" ? "转写中" : "准备转写");
    ui->transcriptBadgeLabel->setToolTip("本场成员可查阅已保存的转写，识别可能有误");
    ui->meetingArchiveButton->setVisible(!narrow);
    ui->backHomeButton->setVisible(!minimal);
    ui->roomPanelToggleButton->setVisible(!minimal);
    ui->meetingCopyButton->setVisible(!minimal || !isRecording);
    ui->meetingArchiveButton->setToolButtonStyle(isCompactMeetingLayout() ? Qt::ToolButtonIconOnly : Qt::ToolButtonTextBesideIcon);
    ui->askAiButton->setText(narrow ? "助手" : "会议助手");
}

void MainWindow::updatePrimaryActionTexts()
{
    if (!surfaceReady) return;
    const int available = ui->centralwidget->width();
    const int unit = DesktopStyle::bodySize();
    const bool shortRow = available < 44 * unit;
    const bool capturing = videoWorker || isPublishing;
    const bool sharing = localScreenShareOn;
    const QColor ink("#F1F5F6"), active("#67DDCA"), off("#FF949D");
    ui->startMeetingButton->setVisible(!capturing);
    ui->startMeetingButton->setEnabled(!startingMedia && !workspaceJoining && signalConnected);
    ui->startMeetingButton->setText(startingMedia ? "正在开启…" : "开启音视频");
    ui->microphoneButton->setVisible(capturing);
    ui->cameraButton->setVisible(capturing);
    ui->cameraDevicecomboBox->setEnabled(!capturing && !startingMedia);
    ui->audioDevicecomboBox->setEnabled(!capturing && !startingMedia);
    selfMicToggleAction->setEnabled(capturing);
    selfCamToggleAction->setEnabled(capturing && !sharing);
    selfShareToggleAction->setEnabled(sharing || (capturing && localVideoOn));
    ui->cameraButton->setEnabled(selfCamToggleAction->isEnabled());
    ui->shareButton->setEnabled(selfShareToggleAction->isEnabled());
    ui->microphoneButton->setText(localAudioOn ? "静音" : "取消静音");
    ui->cameraButton->setText(sharing ? (shareUnavailable ? "已暂停" : "共享中") : localVideoOn ? "关视频" : "开视频");
    ui->shareButton->setText(sharing ? "停止共享" : "共享");
    ui->startRecordButton->setText(isRecording ? "停止录制" : "录制");
    ui->startRecordButton->setToolTip(isRecording ? "停止并保存本机录制" : "录制本机音视频；仅观看时需先聚焦一位成员");
    ui->microphoneButton->setToolTip(selfMicToggleAction->text());
    ui->cameraButton->setToolTip(sharing ? "停止共享后可切换摄像头" : selfCamToggleAction->text());
    ui->shareButton->setToolTip(sharing ? "停止共享，切回摄像头" : "先开启视频，再选择屏幕或窗口");
    recordAction->setText(isRecording ? "停止本机录制" : "开始本机录制");
    setIcon(ui->microphoneButton, localAudioOn ? Symbol::Mic : Symbol::Muted, localAudioOn ? ink : off);
    setIcon(ui->cameraButton, localVideoOn ? Symbol::Video : Symbol::CameraOff, localVideoOn ? ink : off);
    setIcon(ui->shareButton, sharing ? Symbol::Stop : Symbol::Share, sharing ? active : ink);
    setIcon(ui->startRecordButton, isRecording ? Symbol::Stop : Symbol::Record, isRecording ? off : ink);
    ui->deviceMenuButton->setVisible(available >= 54*unit || (!capturing && !shortRow));
    ui->beautyMenuButton->setVisible(available >= 60*unit);
    ui->membersButton->setVisible(available >= 49*unit);
    ui->chatButton->setVisible(!shortRow);
    ui->startRecordButton->setVisible(isRecording || available >= 46*unit);
    ui->shareButton->setVisible(capturing || !shortRow);
    ui->startReceiveButton->setText(shortRow ? "离开" : "离开会议");
    for (auto* button : {ui->microphoneButton,ui->cameraButton,ui->shareButton,ui->startRecordButton}) {
        button->setToolButtonStyle(available < unit*32 ? Qt::ToolButtonIconOnly : Qt::ToolButtonTextUnderIcon);
        button->setAccessibleName(button->text());
    }
    updateMeetingHeaderUi();
    updateNoticeText();
    placePreview();
}

void MainWindow::updateRoomPanelToggleText()
{
    if (!surfaceReady) return;
    const bool visible = roomDock->isVisible();
    ui->roomPanelToggleButton->setChecked(visible);
    ui->roomPanelToggleButton->setToolTip(visible ? "收起协作侧栏" : "打开协作侧栏");
    ui->roomPanelToggleButton->setAccessibleName(ui->roomPanelToggleButton->toolTip());
    ui->chatButton->setChecked(visible && ui->roomTabWidget->currentWidget()==ui->chatTab);
    ui->membersButton->setChecked(visible && ui->roomTabWidget->currentWidget()==ui->memberTab);
}

void MainWindow::updateRoomDockPresentation()
{
    if (!surfaceReady || changingDock || roomDock->isHidden()) return;
    const QScopedValueRollback<bool> guard(changingDock, true);
    const bool board = ui->roomTabWidget->currentWidget()==ui->whiteboardTab;
    const int desired = board ? 440 : 344;
    const bool compact = width() < 560 + desired || height() < 440;
    auto* detach = roomDock->findChild<QPushButton*>("detachPanel");
    detach->setVisible(!compact);
    if (compact && !roomDock->isFloating()) {
        automaticFloat = true;
        roomDock->setFloating(true);
        const auto screenRect = screen()->availableGeometry();
        roomDock->resize(QSize(desired, qMax(420, height()-80)).boundedTo(screenRect.size()-QSize(20,70)));
        const auto meeting = frameGeometry();
        const int position = meeting.right()+12+roomDock->width() <= screenRect.right() ? meeting.right()+12 :
                             meeting.left()-roomDock->width()-12 >= screenRect.left() ? meeting.left()-roomDock->width()-12 :
                             meeting.right()-roomDock->width()-12;
        roomDock->move(qBound(screenRect.left(), position, screenRect.right()-roomDock->width()),
                       qBound(screenRect.top(), frameGeometry().top()+32, screenRect.bottom()-roomDock->height()-50));
    } else if (!compact && automaticFloat) {
        automaticFloat = false;
        roomDock->setFloating(false);
    }
    if (!roomDock->isFloating()) {
        roomDock->setMaximumWidth(qBound(316, width()-560, 540));
        resizeDocks({roomDock}, {desired}, Qt::Horizontal);
    } else {
        roomDock->setMaximumWidth(QWIDGETSIZE_MAX);
    }
}

void MainWindow::openPanel(QWidget* page)
{
    if (!page) return;
    ui->roomTabWidget->setCurrentWidget(page);
    roomDock->show();
    updateRoomDockPresentation();
    roomDock->raise();
    updateRoomPanelToggleText();
    if (page == ui->chatTab) chatInputEdit->setFocus();
}

void MainWindow::applyResponsiveLayout()
{
    if (!surfaceReady) return;
    updateRoomDockPresentation();
    updatePrimaryActionTexts();
    updateRoomPanelToggleText();
    updateMeetingStatsUi();
}

void MainWindow::setupRemoteGridUi()
{
    remoteContainer = new QWidget(ui->remoteStageFrame);
    remoteContainer->setObjectName("remoteContainer");
    ui->remoteStageLayout->setContentsMargins(8,6,8,6);
    ui->remoteStageLayout->removeWidget(ui->remoteVideolabel);
    ui->remoteStageLayout->addWidget(remoteContainer, 1);
    remoteStack = new QStackedLayout(remoteContainer);
    remoteStack->setContentsMargins(0,0,0,0);
    remoteGridPage = new QWidget(remoteContainer);
    remoteGridLayout = new QGridLayout(remoteGridPage);
    remoteGridLayout->setContentsMargins(0,0,0,0);
    remoteGridLayout->setSpacing(8);
    remoteStack->addWidget(remoteGridPage);
    remoteStack->addWidget(ui->remoteVideolabel);
    ui->remoteVideolabel->setAlignment(Qt::AlignCenter);
    ui->remoteVideolabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
    ui->remoteVideolabel->setStyleSheet("background:#0B1015;color:#F1F5F6;");
    ui->remoteVideolabel->installEventFilter(this);
    ui->localVideolabel->setParent(remoteContainer);
    ui->localVideolabel->hide();
    ui->localVideolabel->setAttribute(Qt::WA_TransparentForMouseEvents);
    ui->localVideolabel->setStyleSheet("background:#13181D;border:2px solid #B5C5CE;");
    focusStatusLabel = ui->focusStatusLabel;
    focusStatusLabel->setTextFormat(Qt::PlainText);
    focusStatusLabel->setMinimumWidth(0);
    focusStatusLabel->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);
    ui->focusBarLayout->setStretch(1,1);
    ui->focusBarFrame->hide();
    for (int index = 0; index < 9; ++index) {
        RemoteTile tile;
        tile.frame = new QFrame(remoteGridPage);
        tile.frame->setObjectName("meetingTile"+QString::number(index));
        tile.frame->setStyleSheet(QStringLiteral(R"(
            QFrame#%1 { background:#1E262D; border-radius:10px; }
            QLabel { color:#F1F5F6; font-size:%2px; font-family:"Microsoft YaHei UI"; }
            QLabel#memberStatus { color:#B5C5CE; font-size:%3px; }
            QPushButton { color:#9CF2E4; padding:3px 6px; border:2px solid transparent; border-radius:6px; }
            QPushButton:hover { background:#30444B; }
            QPushButton:focus { border-color:#67DDCA; }
        )").arg(tile.frame->objectName()).arg(DesktopStyle::bodySize()).arg(DesktopStyle::bodySize()-1));
        auto* layout = new QVBoxLayout(tile.frame);
        layout->setContentsMargins(2,2,2,4);
        layout->setSpacing(3);
        auto* surface = new QStackedWidget(tile.frame);
        tile.surface = surface;
        surface->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
        tile.portrait = new QLabel(surface);
        tile.portrait->setAlignment(Qt::AlignCenter);
        tile.portrait->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Ignored);
        tile.videoLabel = new VideoFrameView(surface);
        tile.videoLabel->setAlignment(Qt::AlignCenter);
        tile.videoLabel->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Ignored);
        surface->addWidget(tile.portrait);
        surface->addWidget(tile.videoLabel);
        layout->addWidget(surface,1);
        auto* caption = new QHBoxLayout;
        caption->setContentsMargins(8,0,6,0);
        caption->setSpacing(8);
        tile.avatarLabel = new QLabel(tile.frame);
        tile.avatarLabel->setFixedSize(24,24);
        tile.nameLabel = new QLabel(tile.frame);
        tile.nameLabel->setTextFormat(Qt::PlainText);
        tile.nameLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        tile.stateLabel = new QLabel(tile.frame);
        tile.stateLabel->setObjectName("memberStatus");
        tile.focusButton = new QPushButton("聚焦",tile.frame);
        tile.focusButton->setMinimumHeight(32);
        tile.focusButton->setCursor(Qt::PointingHandCursor);
        tile.focusButton->setObjectName("focusMember"+QString::number(index));
        connect(tile.focusButton, &QPushButton::clicked, this, [this,index] { focusMember(remoteTiles.at(index).stream); });
        caption->addWidget(tile.avatarLabel);
        caption->addWidget(tile.nameLabel,1);
        caption->addWidget(tile.stateLabel);
        caption->addWidget(tile.focusButton);
        layout->addLayout(caption);
        for (auto* view : QList<QWidget*>{tile.frame,tile.videoLabel,tile.portrait}) {
            view->setProperty("tileIndex",index);
            view->installEventFilter(this);
        }
        tile.frame->hide();
        remoteTiles.append(tile);
    }
    remoteContainer->installEventFilter(this);
}

void MainWindow::arrangeTiles()
{
    if (!remoteGridLayout) return;
    const int count = streamToTile.size();
    const auto size = remoteContainer->size();
    int best = 1;
    double score = 0;
    for (int columns = 1; columns <= qMin(count,3); ++columns) {
        const int rows = (count + columns - 1) / columns;
        if (rows > 3) continue;
        const double width = (size.width()-(columns-1)*8)/double(columns);
        const double height = (size.height()-(rows-1)*8)/double(rows)-42;
        const double area = qMin(width*9/16, height);
        if (area > score) { score=area; best=columns; }
    }
    const int tileWidth = (size.width() - (best-1)*8) / best;
    const bool compact = tileWidth < 18 * DesktopStyle::bodySize();
    for (int index = 0; index < count; ++index) {
        auto& tile = remoteTiles[index];
        tile.avatarLabel->setVisible(!compact);
        const auto status = tile.stateLabel->toolTip();
        tile.stateLabel->setText(compact ? status.section(" · ",0,0) : status);
        tile.stateLabel->setVisible(!status.isEmpty() && tileWidth >= 160);
        const int reserved = 18 + (compact ? 0 : 32)
            + (tile.focusButton->isHidden() ? 0 : 8 + tile.focusButton->sizeHint().width())
            + (tile.stateLabel->isHidden() ? 0 : 8 + tile.stateLabel->sizeHint().width());
        const auto user = memberStates.value(tile.stream).user;
        const auto label = compact && !user.isEmpty() ? user : tile.nameLabel->toolTip();
        tile.nameLabel->setText(tile.nameLabel->fontMetrics().elidedText(label,Qt::ElideRight,qMax(20,tileWidth-reserved)));
    }
    if (gridColumns == best && gridCount == count) return;
    gridColumns = best;
    gridCount = count;
    while (auto* item = remoteGridLayout->takeAt(0)) delete item;
    const int rows = (count+best-1)/best;
    for (int index = 0; index < remoteTiles.size(); ++index) {
        auto& tile = remoteTiles[index];
        if (index < count) remoteGridLayout->addWidget(tile.frame,index/best,index%best);
        tile.frame->setVisible(index < count);
    }
    for (int index = 0; index < 3; ++index) {
        remoteGridLayout->setColumnStretch(index,index < best ? 1 : 0);
        remoteGridLayout->setRowStretch(index,index < rows ? 1 : 0);
    }
}

void MainWindow::placePreview()
{
    if (!remoteContainer) return;
    const bool allowed = focusMode && focusedStream != selfStream && !memberStates.value(focusedStream).share
                         && !localScreenShareOn && localVideoOn && videoWorker && !meetingStopped;
    ui->previewButton->setVisible(allowed);
    ui->previewButton->setText(previewEnabled ? "隐藏小窗" : "显示小窗");
    ui->localVideolabel->setVisible(allowed && previewEnabled);
    if (!allowed || !previewEnabled) return;
    const int edge = qMin(160,remoteContainer->width()/4);
    ui->localVideolabel->setGeometry(remoteContainer->width()-edge-18,remoteContainer->height()-edge*9/16-18,edge,edge*9/16);
    ui->localVideolabel->raise();
}

void MainWindow::syncRemoteContainerGeometry()
{
    arrangeTiles();
    placePreview();
}

void MainWindow::refreshRemoteTiles()
{
    if (!remoteContainer) return;
    QStringList streams = memberStates.keys();
    std::sort(streams.begin(),streams.end(),[this](const QString& left, const QString& right) {
        const auto first = memberStates.value(left);
        const auto second = memberStates.value(right);
        if (first.share != second.share) return first.share;
        if (first.host != second.host) return first.host;
        if (first.cohost != second.cohost) return first.cohost;
        return left < right;
    });
    streamToTile.clear();
    for (int index = 0; index < remoteTiles.size(); ++index) {
        auto& tile = remoteTiles[index];
        const auto stream = streams.value(index);
        if (stream != tile.stream) {
            tile.videoLabel->clear();
            tile.hasFrame = false;
            tile.stream = stream;
        }
        if (stream.isEmpty()) {
            tile.portrait->clear();
            tile.avatarLabel->clear();
            tile.nameLabel->clear();
            continue;
        }
        streamToTile.insert(stream,index);
        const auto state = memberStates.value(stream);
        const bool own = stream == selfStream;
        const bool showing = state.pub && (own ? localVideoOn : state.video);
        QString name = state.user.isEmpty() ? stream : state.user;
        if (own) name += "（我）";
        if (state.host) name += " · 主持人";
        else if (state.cohost) name += " · 联席主持人";
        tile.nameLabel->setToolTip(name);
        auto* avatars = AvatarStore::instance();
        tile.avatarLabel->setPixmap(avatars->icon(state.user,24).pixmap(24,24));
        const int diameter = streams.size() < 3 ? 84 : 48;
        tile.portrait->setPixmap(avatars->icon(state.user,diameter).pixmap(diameter,diameter));
        const QString status = !state.pub ? "仅观看" : state.share ? "共享中" : !showing ? "视频关" : "";
        QStringList flags;
        if (state.pub && !(own ? localAudioOn : state.audio)) flags << "静音";
        if (!status.isEmpty()) flags << status;
        tile.stateLabel->setToolTip(flags.join(" · "));
        tile.focusButton->setVisible(state.pub);
        tile.focusButton->setAccessibleName("聚焦 " + name);
        tile.frame->setAccessibleName(name + " " + tile.stateLabel->toolTip());
        if (!showing) {
            tile.hasFrame = false;
            tile.videoLabel->clear();
            latestRemoteFrames.remove(stream);
            if (focusMode && focusedStream == stream) ui->remoteVideolabel->setText("摄像头已关闭");
        }
        tile.surface->setCurrentWidget(tile.hasFrame ? static_cast<QWidget*>(tile.videoLabel) : tile.portrait);
        if (showing && !tile.hasFrame && latestRemoteFrames.contains(stream)) applyTileFrame(stream, latestRemoteFrames.value(stream));
    }
    arrangeTiles();
    remoteStack->setCurrentWidget(focusMode ? ui->remoteVideolabel : remoteGridPage);
    updateFocusStatusBadge();
    placePreview();
}

void MainWindow::focusMember(const QString& stream)
{
    if (!memberStates.value(stream).pub) {
        showMeetingNotice("该成员尚未开启音视频");
        return;
    }
    ui->remoteVideolabel->setText("等待视频画面…");
    preferredRemoteStream = stream;
    startPullStream(stream);
    if (latestRemoteFrames.contains(stream)) ui->remoteVideolabel->setFrame(latestRemoteFrames.value(stream));
    refreshRemoteTiles();
    ui->returnGridButton->setFocus();
}

void MainWindow::returnToGrid()
{
    setFocusFullScreen(false);
    const int previous = streamToTile.value(focusedStream,-1);
    focusMode = false;
    focusedStream.clear();
    currentRemoteStream.clear();
    ui->remoteVideolabel->clear();
    applyFocusAudioRouting();
    refreshRemoteTiles();
    if (previous >= 0) remoteTiles[previous].focusButton->setFocus();
}

void MainWindow::setFocusFullScreen(bool enabled)
{
    if (focusPreviewFullScreen == enabled || (enabled && !focusMode)) return;
    focusPreviewFullScreen = enabled;
    if (enabled) {
        dockWasVisible = roomDock->isVisible();
        priorWindowState = windowState();
        priorFocus = focusWidget();
        roomDock->hide();
        showFullScreen();
        ui->fullScreenButton->setFocus();
    } else {
        setWindowState(priorWindowState);
        roomDock->setVisible(dockWasVisible && !meetingStopped);
        if (priorFocus && priorFocus->isVisible()) priorFocus->setFocus();
        priorFocus.clear();
    }
    updateFocusStatusBadge();
    applyResponsiveLayout();
}

void MainWindow::updateFocusStatusBadge()
{
    if (!focusStatusLabel) return;
    ui->focusBarFrame->setVisible(focusMode);
    if (!focusMode) return;
    const auto state = memberStates.value(focusedStream);
    const QString name = state.user.isEmpty() ? focusedStream : state.user;
    const bool audio = focusedStream == selfStream ? localAudioOn : state.audio;
    focusStatusLabel->setText(name + (state.share ? " · 共享中" : "") + (audio ? "" : " · 静音"));
    focusStatusLabel->setToolTip(focusStatusLabel->text());
    ui->fullScreenButton->setText(focusPreviewFullScreen ? "退出全屏" : "全屏");
    ui->fullScreenButton->setToolTip(focusPreviewFullScreen ? "退出全屏 (Esc)" : "全屏查看 (双击画面)");
    setIcon(ui->fullScreenButton, focusPreviewFullScreen ? Symbol::Collapse : Symbol::Expand);
}
