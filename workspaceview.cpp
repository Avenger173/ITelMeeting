#include "workspaceview.h"
#include "avatarstore.h"
#include "desktopstyle.h"
#include "meetinginvite.h"

#include <QBoxLayout>
#include <QDateTime>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QRandomGenerator>
#include <QResizeEvent>
#include <QScrollArea>
#include <QStackedWidget>
#include <QStyle>

using namespace DesktopStyle;

namespace {
class MeetingPanel : public QWidget {
public:
    using QWidget::QWidget;
protected:
    void paintEvent(QPaintEvent*) override
    {
        const auto theme = colors();
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setBrush(theme.tint(6));
        painter.setPen(theme.highContrast ? QPen(theme.text) : QPen(Qt::NoPen));
        painter.drawRoundedRect(rect().adjusted(1, 1, -1, -1), 16, 16);
        if (width() < 510 || theme.highContrast) return;
        const int span = qMin(width() / 3, 260);
        painter.translate(width() - span - 16, 28);
        painter.scale(span / 210.0, 1);
        painter.setPen(QPen(theme.tint(24), 1.1));
        for (int line = 0; line < 8; ++line) {
            QPainterPath trace;
            trace.moveTo(0, 0);
            trace.cubicTo(48, 0, 57, -35 + line * 6, 99, -2);
            trace.cubicTo(144, 36 - line * 6, 155, 0, 210, 0);
            painter.drawPath(trace);
        }
    }
};

void setButtonIcon(QPushButton* control, Symbol symbol, const QColor& color, int size = 19)
{
    control->setIcon(icon(symbol, color));
    control->setIconSize(QSize(size, size));
}
}

class RecentMeetingRow : public QPushButton {
public:
    explicit RecentMeetingRow(QWidget* parent) : QPushButton(parent)
    {
        setCursor(Qt::PointingHandCursor);
        auto* layout = new QHBoxLayout(this);
        layout->setContentsMargins(12, 10, 12, 10);
        layout->setSpacing(12);
        avatar = label({}, "avatar", this);
        layout->addWidget(avatar);
        auto* details = new QVBoxLayout;
        details->setSpacing(3);
        title = label({}, "field", this);
        time = label({}, "hint", this);
        details->addWidget(title);
        details->addWidget(time);
        layout->addLayout(details, 1);
        state = label({}, "secondary", this);
        state->setWordWrap(false);
        layout->addWidget(state);
        arrow = label({}, "arrow", this);
        layout->addWidget(arrow);
        for (auto* child : findChildren<QLabel*>()) child->setAttribute(Qt::WA_TransparentForMouseEvents);
    }

    QSize sizeHint() const override { return layout()->sizeHint().expandedTo(QSize(0, 68)); }
    QSize minimumSizeHint() const override { return layout()->minimumSize(); }

    void setRecord(const QJsonObject& data)
    {
        sessionId = data.value("session_id").toString();
        owner = data.value("owner").toString();
        title->setText(QStringLiteral("会议 %1").arg(data.value("room").toString()));
        const auto started = QDateTime::fromMSecsSinceEpoch(data.value("started_ms").toInteger());
        time->setText(started.toString(QStringLiteral("yyyy 年 M 月 d 日   HH:mm")));
        const auto status = data.value("state").toString();
        state->setText(status == "active" ? QStringLiteral("进行中") : status == "ended" ? QStringLiteral("已结束")
                       : status == "legacy" ? QStringLiteral("旧记录") : QStringLiteral("已中断"));
        const QString identity = owner.isEmpty() ? QStringLiteral("发起人未知") : QStringLiteral("发起人：") + owner;
        setToolTip(identity);
        setAccessibleName(QStringList{title->text(), time->text(), identity, state->text(), QStringLiteral("查看会议记录")}.join(" · "));
        refresh();
    }

    void refresh()
    {
        if (sessionId.isEmpty()) return;
        avatar->setPixmap(AvatarStore::instance()->icon(owner, 36).pixmap(QSize(36, 36)));
        arrow->setPixmap(DesktopStyle::icon(Symbol::Chevron, colors().secondary).pixmap(QSize(16, 16)));
    }

    void reset()
    {
        hide();
        sessionId.clear();
        owner.clear();
        setToolTip({});
        setAccessibleName({});
        for (auto* field : {avatar, title, time, state}) field->clear();
    }

    QString sessionId;
private:
    QString owner;
    QLabel *avatar, *title, *time, *state, *arrow;
};

WorkspaceView::WorkspaceView(QWidget* archive, QWidget* parent) : QWidget(parent)
{
    setObjectName("workbenchRoot");
    shell = new QBoxLayout(QBoxLayout::LeftToRight, this);
    shell->setContentsMargins(0, 0, 0, 0);
    shell->setSpacing(0);
    navigation = new QWidget(this);
    navigation->setObjectName("navigation");
    navigation->setAttribute(Qt::WA_StyledBackground);
    navigationLayout = new QBoxLayout(QBoxLayout::TopToBottom, navigation);
    navigationLayout->setSpacing(6);
    menuButton = button({}, "workspaceMenuButton", "icon", navigation);
    menuButton->setAccessibleName(QStringLiteral("导航菜单"));
    menuButton->setToolTip(menuButton->accessibleName());
    navigationLayout->addWidget(menuButton);
    auto* brandRow = new QHBoxLayout;
    brandRow->setContentsMargins(6, 0, 6, 0);
    brandRow->setSpacing(9);
    logo = label({}, "logo", navigation);
    brand = label("SmartMeet", "brand", navigation);
    brand->setWordWrap(false);
    brandRow->addWidget(logo, 0, Qt::AlignCenter);
    brandRow->addWidget(brand, 1);
    navigationLayout->addLayout(brandRow);
    navigationLayout->addSpacing(20);
    meetingNav = button(QStringLiteral("智能组会"), "navMeetingButton", "nav", navigation);
    archiveNav = button(QStringLiteral("会议记录"), "navArchivesButton", "nav", navigation);
    recordings = button(QStringLiteral("本地录像"), "navRecordingsButton", "nav", navigation);
    for (auto* control : {meetingNav, archiveNav, recordings}) {
        control->setAccessibleName(control->text());
        control->setToolTip(control->text());
    }
    recordings->setToolTip(QStringLiteral("打开本地录像文件夹"));
    for (auto* control : {meetingNav, archiveNav}) {
        control->setCheckable(true);
        navigationLayout->addWidget(control);
    }
    navigationLayout->addStretch();
    navigationLayout->addWidget(recordings);
    profile = button({}, "navProfileButton", "icon", navigation);
    profile->setIconSize(QSize(32, 32));
    profile->setMinimumHeight(44);
    navigationLayout->addWidget(profile);
    shell->addWidget(navigation);

    pages = new QStackedWidget(this);
    shell->addWidget(pages, 1);
    auto* scroll = new QScrollArea(pages);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidgetResizable(true);
    lobby = scroll;
    auto* sheet = new QWidget(scroll);
    sheet->setObjectName("workspaceContent");
    auto* centered = new QVBoxLayout(sheet);
    centered->setContentsMargins(0, 0, 0, 0);
    content = new QWidget(sheet);
    content->setMaximumWidth(948);
    content->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    centered->addWidget(content);
    bodyLayout = new QVBoxLayout(content);
    bodyLayout->setSpacing(16);

    auto* heading = new QHBoxLayout;
    heading->addWidget(label(QStringLiteral("智能组会"), "title", content), 1);
    createMode = button(QStringLiteral("创建会议"), "newMeetingButton", "outline", content);
    heading->addWidget(createMode);
    bodyLayout->addLayout(heading);
    activePanel = new QWidget(content);
    activeLayout = new QBoxLayout(QBoxLayout::LeftToRight, activePanel);
    activeLayout->setContentsMargins(0, 0, 0, 0);
    activeLabel = label({}, "field", activePanel);
    copy = button(QStringLiteral("复制邀请"), "copyMeetingLinkButton", "link", activePanel);
    resume = button(QStringLiteral("返回会议"), "backToMeetingButton", "outline", activePanel);
    activeLayout->addWidget(activeLabel, 1);
    activeLayout->addWidget(copy);
    activeLayout->addWidget(resume);
    bodyLayout->addWidget(activePanel);
    activePanel->hide();

    panel = new MeetingPanel(content);
    joinLayout = new QVBoxLayout(panel);
    joinLayout->setSpacing(12);
    entryLabel = label(QStringLiteral("会议码或邀请链接"), "heading", panel);
    joinLayout->addWidget(entryLabel);
    entryLayout = new QBoxLayout(QBoxLayout::LeftToRight);
    entryLayout->setSpacing(10);
    roomEntry = new QLineEdit(panel);
    roomEntry->setObjectName("workspaceRoomEntry");
    roomEntry->setMinimumHeight(46);
    addClearAction(roomEntry);
    entryLabel->setBuddy(roomEntry);
    entryLayout->addWidget(roomEntry, 1);
    auto* actions = new QHBoxLayout;
    random = button(QStringLiteral("随机生成"), "randomRoomButton", "link", panel);
    create = button(QStringLiteral("创建并加入"), "createMeetingButton", "primary", panel);
    join = button(QStringLiteral("加入会议"), "enterMeetingButton", "primary", panel);
    actions->addWidget(random);
    actions->addWidget(create);
    actions->addWidget(join);
    for (auto* control : {create, join}) control->setMinimumHeight(46);
    entryLayout->addLayout(actions);
    joinLayout->addLayout(entryLayout);
    auto* safety = new QHBoxLayout;
    safety->setSpacing(6);
    lock = label({}, "lock", panel);
    privacy = label(QStringLiteral("入会后由你决定何时开启麦克风和摄像头"), "hint", panel);
    safety->addWidget(lock);
    safety->addWidget(privacy, 1);
    joinLayout->addLayout(safety);
    hint = label({}, "hint", panel);
    hint->setObjectName("inviteHint");
    joinLayout->addWidget(hint);
    bodyLayout->addWidget(panel);

    bodyLayout->addSpacing(2);
    auto* recentHeading = new QHBoxLayout;
    recentHeading->addWidget(label(QStringLiteral("最近会议"), "heading", content), 1);
    auto* all = button(QStringLiteral("查看全部"), "allMeetingsButton", "link", content);
    recentHeading->addWidget(all);
    bodyLayout->addLayout(recentHeading);
    auto* recentList = new QVBoxLayout;
    recentList->setSpacing(2);
    emptyIcon = label({}, "emptyIcon", content);
    emptyIcon->setAlignment(Qt::AlignCenter);
    empty = label({}, "secondary", content);
    empty->setObjectName("recentNotice");
    empty->setAlignment(Qt::AlignCenter);
    recentList->addWidget(emptyIcon);
    recentList->addWidget(empty);
    for (int index = 0; index < 3; ++index) {
        auto* row = new RecentMeetingRow(content);
        row->setObjectName(QString("recentMeeting%1").arg(index));
        recentList->addWidget(row);
        rows << row;
        connect(row, &QPushButton::clicked, this, [this, row] {
            if (!row->sessionId.isEmpty()) emit recentRequested(row->sessionId);
        });
    }
    bodyLayout->addLayout(recentList);
    bodyLayout->addStretch(1);
    scroll->setWidget(sheet);
    pages->addWidget(scroll);
    auto* archiveScroll = new QScrollArea(pages);
    archiveScroll->setFrameShape(QFrame::NoFrame);
    archiveScroll->setWidgetResizable(true);
    archiveScroll->setWidget(archive);
    pages->addWidget(archiveScroll);

    connect(profile, &QPushButton::clicked, this, &WorkspaceView::profileRequested);
    connect(meetingNav, &QPushButton::clicked, this, &WorkspaceView::showLobby);
    connect(archiveNav, &QPushButton::clicked, this, [this] { updateNavigation(); emit archivesRequested(); });
    connect(all, &QPushButton::clicked, this, &WorkspaceView::archivesRequested);
    connect(recordings, &QPushButton::clicked, this, &WorkspaceView::recordingsRequested);
    connect(menuButton, &QPushButton::clicked, this, [this] {
        QMenu menu(navigation);
        menu.addAction(QStringLiteral("智能组会"), this, &WorkspaceView::showLobby);
        menu.addAction(QStringLiteral("会议记录"), this, &WorkspaceView::archivesRequested);
        menu.addSeparator();
        menu.addAction(QStringLiteral("打开本地录像文件夹"), this, &WorkspaceView::recordingsRequested);
        menu.exec(menuButton->mapToGlobal(QPoint(0, menuButton->height())));
    });
    connect(copy, &QPushButton::clicked, this, &WorkspaceView::copyRequested);
    connect(resume, &QPushButton::clicked, this, &WorkspaceView::returnRequested);
    connect(createMode, &QPushButton::clicked, this, [this] {
        setCreating(!creating);
        roomEntry->setFocus();
    });
    connect(random, &QPushButton::clicked, this, [this] {
        roomEntry->setText(QString::number(QRandomGenerator::global()->bounded(100000, 1000000)));
        setHint({});
    });
    connect(roomEntry, &QLineEdit::textChanged, this, [this] { setHint({}); });
    connect(roomEntry, &QLineEdit::returnPressed, this, &WorkspaceView::submit);
    connect(join, &QPushButton::clicked, this, &WorkspaceView::submit);
    connect(create, &QPushButton::clicked, this, &WorkspaceView::submit);
    connect(AvatarStore::instance(), &AvatarStore::changed, this, &WorkspaceView::refreshAvatars);
    setCreating(false);
    setAccount({});
    refreshStyle();
    roomEntry->setFocus();
}

void WorkspaceView::setCreating(bool enabled)
{
    if (enabled) joinDraft = roomEntry->text();
    creating = enabled;
    createMode->setText(enabled ? QStringLiteral("返回加入") : QStringLiteral("创建会议"));
    createMode->setIcon(enabled ? QIcon() : icon(Symbol::Plus, colors().accent));
    entryLabel->setText(enabled ? QStringLiteral("设置会议码") : QStringLiteral("会议码或邀请链接"));
    roomEntry->setAccessibleName(entryLabel->text());
    roomEntry->setPlaceholderText(enabled ? QStringLiteral("输入自定的 6 位数字") : QStringLiteral("输入 6 位会议码或粘贴邀请链接"));
    roomEntry->setMaxLength(512);
    roomEntry->setText(enabled ? QString() : joinDraft);
    create->setVisible(enabled);
    random->setVisible(enabled);
    join->setVisible(!enabled);
    setHint({});
    updateLayout();
}

void WorkspaceView::submit()
{
    const auto input = roomEntry->text().trimmed();
    const auto room = creating ? input : MeetingInvite::roomFromText(input);
    if (!MeetingInvite::validRoom(room)) {
        setHint(creating ? QStringLiteral("请设置 6 位数字会议码，或使用随机生成。")
                         : QStringLiteral("请填写 6 位数字会议码，或粘贴有效的 SmartMeet 邀请链接。"), true);
        roomEntry->setFocus();
        return;
    }
    emit joinRequested(room, creating);
}

void WorkspaceView::setInvitation(const QString& room)
{
    if (creating) setCreating(false);
    roomEntry->setText(room);
    setHint(QStringLiteral("已识别邀请：会议 %1。请确认后点击加入。").arg(room));
    showLobby();
}

void WorkspaceView::setActiveRoom(const QString& room)
{
    activePanel->setVisible(!room.isEmpty());
    activeLabel->setText(QStringLiteral("正在参会 · %1").arg(room));
    if (!room.isEmpty()) {
        if (creating) setCreating(false);
        roomEntry->setText(room);
        setHint({});
    }
}

void WorkspaceView::setHint(const QString& message, bool error)
{
    hint->setProperty("role", error ? "error" : "hint");
    hint->style()->unpolish(hint);
    hint->style()->polish(hint);
    hint->setText(message);
    hint->setVisible(!message.isEmpty());
}

void WorkspaceView::setAccount(const QString& identity)
{
    if (!account.isEmpty() && identity != account) {
        joinDraft.clear();
        setCreating(false);
        setActiveRoom({});
    }
    account = identity;
    profile->setAccessibleName(account.isEmpty() ? QStringLiteral("登录 / 个人资料") : QStringLiteral("账号与头像 · ") + account);
    profile->setToolTip(profile->accessibleName());
    setRecent({}, account.isEmpty() ? QStringLiteral("登录后可查看你参加过的会议") : QStringLiteral("正在读取会议记录…"));
    refreshAvatars();
    updateNavigation();
}

void WorkspaceView::refreshAvatars()
{
    profile->setIcon(account.isEmpty() ? QIcon(QPixmap::fromImage(AvatarStore::preset(5))) : AvatarStore::instance()->icon(account));
    for (auto* row : rows) row->refresh();
}

void WorkspaceView::setRecent(const QJsonArray& records, const QString& notice)
{
    int count = 0;
    if (!account.isEmpty()) {
        for (const auto& entry : records) {
            const auto data = entry.toObject();
            if (data.value("session_id").toString().isEmpty()) continue;
            auto* row = rows.at(count++);
            row->setRecord(data);
            row->show();
            if (count == rows.size()) break;
        }
    }
    for (int index = count; index < rows.size(); ++index) rows[index]->reset();
    emptyIcon->setVisible(!count);
    empty->setVisible(!count);
    empty->setText(notice.isEmpty() ? QStringLiteral("暂无会议记录") : notice);
}

void WorkspaceView::showArchives()
{
    pages->setCurrentIndex(1);
    updateNavigation();
}

void WorkspaceView::showLobby()
{
    pages->setCurrentIndex(0);
    updateNavigation();
}

void WorkspaceView::updateNavigation()
{
    const bool home = pages->currentIndex() == 0;
    meetingNav->setChecked(home);
    archiveNav->setChecked(!home);
    const auto theme = colors();
    setButtonIcon(meetingNav, Symbol::Video, home ? theme.accent : theme.text);
    setButtonIcon(archiveNav, Symbol::History, home ? theme.text : theme.accent);
    setButtonIcon(recordings, Symbol::Folder, theme.secondary);
    const QString name = account.isEmpty() ? QStringLiteral("登录") : account;
    profile->setText(layoutMode == 2 ? QStringLiteral("  ") + profile->fontMetrics().elidedText(name, Qt::ElideRight, navigation->width() - 100) : QString());
}

void WorkspaceView::refreshStyle()
{
    apply(lobby);
    apply(navigation);
    const auto theme = colors();
    setButtonIcon(menuButton, Symbol::Menu, theme.text);
    setButtonIcon(copy, Symbol::Copy, theme.accent);
    if (!creating) setButtonIcon(createMode, Symbol::Plus, theme.accent, 16);
    logo->setPixmap(icon(Symbol::Brand, theme.accent).pixmap(QSize(30, 30)));
    lock->setPixmap(icon(Symbol::Lock, theme.secondary).pixmap(QSize(16, 16)));
    emptyIcon->setPixmap(icon(Symbol::Note, theme.secondary).pixmap(QSize(34, 34)));
    panel->update();
    layoutMode = -1;
    updateLayout();
    refreshAvatars();
}

void WorkspaceView::resizeEvent(QResizeEvent* event)
{
    QWidget::resizeEvent(event);
    updateLayout();
}

void WorkspaceView::updateLayout()
{
    const int body = bodySize();
    const int mode = width() < 880 || height() < 420 ? 0 : width() < 1120 || body > 19 ? 1 : 2;
    if (mode != layoutMode) {
        layoutMode = mode;
        const bool narrow = mode == 0;
        const int rail = mode == 2 ? qMax(184, body * 13) : 68;
        shell->setDirection(narrow ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight);
        navigationLayout->setDirection(narrow ? QBoxLayout::LeftToRight : QBoxLayout::TopToBottom);
        navigationLayout->setContentsMargins(12, narrow ? 6 : 24, 12, narrow ? 6 : 16);
        navigation->setMinimumWidth(narrow ? 0 : rail);
        navigation->setMaximumWidth(narrow ? QWIDGETSIZE_MAX : rail);
        navigation->setSizePolicy(narrow ? QSizePolicy::Expanding : QSizePolicy::Fixed,
                                  narrow ? QSizePolicy::Fixed : QSizePolicy::Expanding);
        brand->setVisible(mode != 1);
        menuButton->setVisible(narrow);
        profile->setProperty("role", mode == 2 ? "account" : "icon");
        profile->style()->unpolish(profile);
        profile->style()->polish(profile);
        for (auto* control : {meetingNav, archiveNav, recordings}) {
            control->setVisible(!narrow);
            control->setText(mode == 2 ? QStringLiteral("  ") + control->accessibleName() : QString());
            control->setProperty("role", mode == 2 ? "nav" : "icon");
            control->style()->unpolish(control);
            control->style()->polish(control);
            control->setMinimumHeight(44);
        }
        updateNavigation();
    }
    const bool small = width() < 680 || height() < 540;
    const int edge = small ? 16 : 32;
    bodyLayout->setContentsMargins(edge, edge, edge, edge);
    bodyLayout->setSpacing(small ? 10 : 16);
    const int inset = small ? 16 : 24;
    joinLayout->setContentsMargins(inset, inset, inset, inset);
    const int usable = width() - (mode == 0 ? 0 : navigation->width()) - 2 * (edge + inset);
    entryLayout->setDirection(usable < body * (creating ? 36 : 31) ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight);
    activeLayout->setDirection(usable < body * 28 ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight);
}
