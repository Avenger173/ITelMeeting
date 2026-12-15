#include "accountdialog.h"
#include "avatarstore.h"
#include "desktopstyle.h"

#include <QFileDialog>
#include <QGridLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QResizeEvent>
#include <QScreen>
#include <QScrollArea>
#include <QScrollBar>
#include <QToolButton>
#include <QVBoxLayout>

using namespace DesktopStyle;

AccountDialog::AccountDialog(const QString& endpoint, const QString& configPath, QWidget* parent)
    : QDialog(parent)
{
    setObjectName("accountDialog");
    setWindowTitle(QStringLiteral("账号与头像"));
    setSizeGripEnabled(true);
    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    scroll = new QScrollArea(this);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidgetResizable(true);
    outer->addWidget(scroll);
    content = new QWidget(scroll);
    content->setObjectName("accountContent");
    auto* layout = new QVBoxLayout(content);
    layout->setContentsMargins(24, 24, 24, 20);
    layout->setSpacing(14);

    auto* identity = new QHBoxLayout;
    identity->setSpacing(12);
    avatar = label({}, "avatar", content);
    avatar->setObjectName("accountAvatarPreview");
    identity->addWidget(avatar);
    auto* titles = new QVBoxLayout;
    titles->setSpacing(4);
    heading = label({}, "heading", content);
    summary = label({}, "secondary", content);
    summary->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    summary->setTextInteractionFlags(Qt::TextSelectableByMouse);
    titles->addWidget(heading);
    titles->addWidget(summary);
    identity->addLayout(titles, 1);
    layout->addLayout(identity);

    loginForm = new QWidget(content);
    auto* form = new QVBoxLayout(loginForm);
    form->setContentsMargins(0, 0, 0, 0);
    form->setSpacing(7);
    auto addField = [this, form](const QString& title, const char* name) {
        auto* caption = label(title, "field", loginForm);
        auto* field = new QLineEdit(loginForm);
        caption->setBuddy(field);
        field->setObjectName(name);
        field->setAccessibleName(title);
        field->setMinimumHeight(40);
        form->addWidget(caption);
        form->addWidget(field);
        return field;
    };
    username = addField(QStringLiteral("账号"), "workspaceUsername");
    username->setPlaceholderText(QStringLiteral("输入账号"));
    addClearAction(username);
    form->addSpacing(4);
    password = addField(QStringLiteral("密码"), "workspacePassword");
    password->setEchoMode(QLineEdit::Password);
    password->setPlaceholderText(QStringLiteral("输入密码"));
    form->addSpacing(10);
    login = button(QStringLiteral("登录"), "workspaceLoginButton", "primary", loginForm);
    auto* signup = button(QStringLiteral("注册账号"), "workspaceRegisterButton", "link", loginForm);
    auto* actions = new QHBoxLayout;
    actions->addWidget(login, 1);
    actions->addWidget(signup);
    form->addLayout(actions);
    layout->addWidget(loginForm);
    connect(username, &QLineEdit::returnPressed, this, [this] { password->setFocus(); });
    connect(password, &QLineEdit::returnPressed, login, &QPushButton::click);
    connect(login, &QPushButton::clicked, this, [this] { authenticate(false); });
    connect(signup, &QPushButton::clicked, this, [this] { authenticate(true); });

    avatarPicker = new QWidget(content);
    auto* pickerLayout = new QVBoxLayout(avatarPicker);
    pickerLayout->setContentsMargins(0, 0, 0, 0);
    pickerLayout->setSpacing(10);
    pickerLayout->addWidget(label(QStringLiteral("选择头像"), "field", avatarPicker));
    choices = new QGridLayout;
    choices->setSpacing(6);
    for (int index = 0; index < 6; ++index) {
        auto* choice = button({}, "presetAvatar", "avatar", avatarPicker);
        choice->setObjectName(QString("presetAvatar%1").arg(index));
        choice->setFixedSize(44, 44);
        choice->setIconSize(QSize(36, 36));
        choice->setIcon(QIcon(QPixmap::fromImage(AvatarStore::preset(index))));
        choice->setAccessibleName(QStringLiteral("系统头像 %1").arg(index + 1));
        choice->setToolTip(choice->accessibleName());
        presets << choice;
        connect(choice, &QPushButton::clicked, this, [this, index] { pickAvatar("preset:" + QString::number(index)); });
    }
    pickerLayout->addLayout(choices);
    auto* upload = button(QStringLiteral("选择照片…"), "uploadAvatarButton", "outline", avatarPicker);
    pickerLayout->addWidget(upload);
    connect(upload, &QPushButton::clicked, this, [this] {
        const QString path = QFileDialog::getOpenFileName(this, QStringLiteral("选择头像照片"), {},
                                                          QStringLiteral("图片 (*.png *.jpg *.jpeg *.webp)"));
        if (path.isEmpty() || account.isEmpty()) return;
        QString error;
        const auto value = AvatarStore::photo(path, &error);
        if (value.isEmpty()) setStatus(error);
        else pickAvatar(value);
    });
    layout->addWidget(avatarPicker);
    status = label({}, "hint", content);
    status->setObjectName("workspaceAccountStatus");
    layout->addWidget(status);
    auto* divider = new QFrame(content);
    divider->setProperty("role", "divider");
    divider->setFixedHeight(1);
    layout->addWidget(divider);
    toggle = new QToolButton(content);
    toggle->setText(QStringLiteral("连接与邀请设置"));
    toggle->setCheckable(true);
    toggle->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    toggle->setArrowType(Qt::RightArrow);
    toggle->setCursor(Qt::PointingHandCursor);
    layout->addWidget(toggle, 0, Qt::AlignLeft);
    advanced = new QWidget(content);
    auto* details = new QVBoxLayout(advanced);
    details->setContentsMargins(0, 0, 0, 0);
    auto* connection = label(QStringLiteral("业务地址：%1\n配置文件：%2").arg(endpoint, configPath), "hint", advanced);
    connection->setTextInteractionFlags(Qt::TextSelectableByMouse);
    connection->setMinimumWidth(0);
    connection->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    details->addWidget(connection);
    auto* install = button(QStringLiteral("启用会议链接唤起"), "installInviteHandlerButton", "outline", advanced);
    details->addWidget(install);
    layout->addWidget(advanced);
    advanced->hide();
    connect(install, &QPushButton::clicked, this, &AccountDialog::installInvitesRequested);
    connect(toggle, &QToolButton::toggled, this, [this](bool shown) {
        toggle->setArrowType(shown ? Qt::DownArrow : Qt::RightArrow);
        advanced->setVisible(shown);
        fitContent();
        if (shown) scroll->ensureWidgetVisible(advanced);
    });
    logout = button(QStringLiteral("退出账号"), "workspaceLogoutButton", "danger", content);
    connect(logout, &QPushButton::clicked, this, &AccountDialog::logoutRequested);
    layout->addWidget(logout);
    layout->addStretch();
    scroll->setWidget(content);
    connect(AvatarStore::instance(), &AvatarStore::changed, this, &AccountDialog::refreshAvatar);
    connect(this, &QDialog::finished, password, &QLineEdit::clear);
    status->hide();
    setAccount({}, false);
    refreshStyle();
}

void AccountDialog::authenticate(bool registerFirst)
{
    if (username->text().trimmed().isEmpty() || (registerFirst && password->text().isEmpty())) {
        setStatus(QStringLiteral("请填写账号和密码。"));
        (username->text().trimmed().isEmpty() ? username : password)->setFocus();
        return;
    }
    emit authenticateRequested(username->text().trimmed(), password->text(), registerFirst);
}

void AccountDialog::pickAvatar(const QString& value)
{
    if (!avatarPicker->isEnabled() || account.isEmpty()) return;
    avatarPicker->setEnabled(false);
    setStatus(QStringLiteral("正在保存头像…"));
    emit avatarRequested(value);
}

void AccountDialog::refreshAvatar()
{
    if (account.isEmpty())
        avatar->setPixmap(icon(Symbol::Brand, colors().accent).pixmap(QSize(46, 46)));
    else
        avatar->setPixmap(AvatarStore::instance()->icon(account, 56).pixmap(QSize(56, 56)));
}

void AccountDialog::setAccount(const QString& identity, bool saving, const QString& suggestedUsername)
{
    account = identity;
    const bool ready = !account.isEmpty();
    heading->setText(ready ? QStringLiteral("个人资料") : QStringLiteral("登录 SmartMeet"));
    summary->setText(ready ? identity : QStringLiteral("下次打开时自动登录"));
    summary->setToolTip(summary->text());
    loginForm->setVisible(!ready);
    avatarPicker->setVisible(ready);
    avatarPicker->setEnabled(ready && !saving);
    logout->setVisible(ready);
    if (ready) {
        username->setText(identity);
        password->clear();
        setStatus(QStringLiteral("头像会同步到成员列表、聊天和会议记录。"));
    } else if (username->text().isEmpty() && !suggestedUsername.isEmpty()) {
        username->setText(suggestedUsername);
    }
    refreshAvatar();
    fitContent();
}

void AccountDialog::setStatus(const QString& message)
{
    status->setText(message);
    status->setVisible(!message.isEmpty());
    fitContent();
}

void AccountDialog::openAccount()
{
    if (!isVisible()) {
        toggle->setChecked(false);
        fitContent();
        scroll->verticalScrollBar()->setValue(0);
        show();
    }
    raise();
    activateWindow();
    if (account.isEmpty()) (username->text().isEmpty() ? username : password)->setFocus();
}

void AccountDialog::refreshStyle()
{
    apply(this);
    refreshAvatar();
    fitContent();
}

void AccountDialog::arrangeChoices(int width)
{
    const int count = width >= 360 ? 6 : 3;
    if (columns == count) return;
    columns = count;
    for (int index = 0; index < presets.size(); ++index) {
        choices->removeWidget(presets[index]);
        choices->addWidget(presets[index], index / columns, index % columns, Qt::AlignCenter);
    }
}

void AccountDialog::resizeEvent(QResizeEvent* event)
{
    QDialog::resizeEvent(event);
    arrangeChoices(event->size().width());
}

void AccountDialog::fitContent()
{
    const auto area = (isVisible() ? screen() : parentWidget()->screen())->availableGeometry();
    const int preferredWidth = qMin(isVisible() ? width() : qMax(374, bodySize() * 24), area.width() - 32);
    arrangeChoices(preferredWidth);
    content->ensurePolished();
    content->layout()->activate();
    const int preferredHeight = content->layout()->totalHeightForWidth(preferredWidth);
    resize(preferredWidth, qMin(qMax(content->minimumSizeHint().height(), preferredHeight) + 4, area.height() - 76));
    if (isVisible()) {
        const auto frame = frameGeometry();
        if (frame.bottom() > area.bottom()) move(frame.left(), qMax(area.top(), area.bottom() - frame.height()));
    }
}
