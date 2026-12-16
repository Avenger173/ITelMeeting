#include "../../accountdialog.h"
#include "../../desktopstyle.h"
#include "../../workspaceview.h"

#include <QAction>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QScrollArea>
#include <QStyleHints>
#include <QTest>
#include <QSignalSpy>
#include <QToolButton>
#include <QTimer>

class WorkspaceCheck : public QObject {
    Q_OBJECT
    QJsonArray meetings() const
    {
        QJsonArray records;
        for (int index = 0; index < 4; ++index) {
            records.append(QJsonObject{{"session_id", QString::number(100 + index)},
                                        {"owner", QString("sample-%1").arg(index)}, {"room", index < 2 ? "204812" : "652318"},
                                        {"started_ms", 1797320400000LL - index * 86400000LL}, {"state", "ended"}});
        }
        return records;
    }

    void snapshot(QWidget& window, const QString& name)
    {
        QTest::qWait(45);
        QVERIFY(window.grab().save("ui1-" + name + ".png"));
    }

private slots:
    void confirmationsHaveSafeDefaults()
    {
        QWidget owner;
        owner.show();
        bool safe = false;
        bool captured = false;
        QTimer::singleShot(60,&owner,[&] {
            auto* box = owner.findChild<QMessageBox*>("desktopMessage");
            if (!box) return;
            auto* cancel = box->button(QMessageBox::No);
            safe = cancel && cancel->text()=="取消" && cancel==box->escapeButton()
                && cancel==box->defaultButton() && box->textFormat()==Qt::PlainText
                && box->button(QMessageBox::Yes)->text()=="移出成员";
            captured = box->grab().save("ui4-confirm.png");
            QTest::keyClick(box,Qt::Key_Return);
        });
        QVERIFY(!DesktopStyle::confirm(&owner,"移出成员？","林夏将离开本场会议，其他成员不受影响。",
                                      "移出成员",DesktopStyle::ActionType::Destructive));
        QVERIFY(safe && captured);
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
        QGuiApplication::styleHints()->setColorScheme(Qt::ColorScheme::Dark);
#endif
        QTimer::singleShot(60,&owner,[&] {
            auto* box = owner.findChild<QMessageBox*>("desktopMessage");
            if (!box) return;
            captured = box->grab().save("ui4-transcription.png");
            box->button(QMessageBox::Yes)->click();
        });
        QVERIFY(DesktopStyle::confirm(&owner,"开启共享转写？",
            "请先告知参会成员。本场公开音轨将用于识别，获授权成员可以查看已保存的文字。\n\n识别可能有误，停止时尚未提交的片段可能丢失。",
            "确认开启"));
        QVERIFY(captured);
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
        QGuiApplication::styleHints()->unsetColorScheme();
#endif
        QTimer::singleShot(60,&owner,[&] {
            auto* box = owner.findChild<QMessageBox*>("desktopMessage");
            if (!box) return;
            captured = box->grab().save("ui4-warning.png");
            QTest::keyClick(box,Qt::Key_Escape);
        });
        DesktopStyle::warning(&owner,"无法保存录像","请选择有写入权限的目录。\nD:/SmartMeetData/Recordings/组会.mp4");
        QVERIFY(captured);
    }

    void invitationsRequireConfirmation()
    {
        WorkspaceView view(new QWidget);
        view.show();
        QSignalSpy request(&view, &WorkspaceView::joinRequested);
        auto* input = view.findChild<QLineEdit*>("workspaceRoomEntry");
        auto* start = view.findChild<QPushButton*>("newMeetingButton");
        view.setInvitation("123456");
        QCOMPARE(input->text(), "123456");
        QCOMPARE(request.count(), 0);
        start->click();
        QVERIFY(input->text().isEmpty());
        input->setText("1234567");
        QTest::keyClick(input, Qt::Key_Return);
        QCOMPARE(request.count(), 0);
        view.findChild<QPushButton*>("randomRoomButton")->click();
        QCOMPARE(input->text().size(), 6);
        input->setText("012345");
        view.findChild<QPushButton*>("createMeetingButton")->click();
        QCOMPARE(request.takeFirst(), QVariantList({"012345", true}));
        start->click();
        QCOMPARE(input->text(), "123456");
        input->setText("smartmeet://join?room=654321");
        QTest::keyClick(input, Qt::Key_Return);
        QCOMPARE(request.takeFirst(), QVariantList({"654321", false}));
        start->click();
        view.setInvitation("765432");
        QCOMPARE(request.count(), 0);
        view.findChild<QPushButton*>("enterMeetingButton")->click();
        QCOMPARE(request.takeFirst(), QVariantList({"765432", false}));
        input->findChild<QAction*>("clearField")->trigger();
        QVERIFY(input->text().isEmpty());
        QVERIFY(view.findChild<QLabel*>("inviteHint")->isHidden());
    }

    void invitationAndAccountIsolation()
    {
        WorkspaceView view(new QWidget);
        auto* input = view.findChild<QLineEdit*>("workspaceRoomEntry");
        auto* start = view.findChild<QPushButton*>("newMeetingButton");
        view.setInvitation("234567");
        view.setAccount({});
        view.setAccount("first");
        QCOMPARE(input->text(), "234567");
        view.setActiveRoom("234567");
        start->click();
        input->setText("123456");
        view.setAccount({});
        view.setAccount("second");
        QVERIFY(input->text().isEmpty());
        QVERIFY(view.findChild<QPushButton*>("createMeetingButton")->isHidden());
        QVERIFY(!view.findChild<QPushButton*>("copyMeetingLinkButton")->isVisibleTo(&view));
        start->click();
        start->click();
        QVERIFY(input->text().isEmpty());
    }

    void recentBySessionNotRoom()
    {
        WorkspaceView view(new QWidget);
        view.setAccount("test");
        view.show();
        view.setRecent(meetings(), {});
        QSignalSpy request(&view, &WorkspaceView::recentRequested);
        auto* second = view.findChild<QPushButton*>("recentMeeting1");
        QVERIFY(second->isVisible());
        second->click();
        QCOMPARE(request.takeFirst().first().toString(), "101");
        QVERIFY(!view.findChild<QPushButton*>("recentMeeting3"));
        view.setAccount({});
        view.setRecent(meetings(), {});
        QVERIFY(second->isHidden());
        QVERIFY(second->accessibleName().isEmpty());
        second->click();
        QCOMPARE(request.count(), 0);
    }

    void lobbyLayouts()
    {
        QWidget host;
        host.resize(800, 380);
        WorkspaceView view(new QWidget, &host);
        view.setAccount(QStringLiteral("陈同学"));
        view.setRecent(meetings(), {});
        view.resize(1160, 680);
        host.show();
        auto* nav = view.findChild<QPushButton*>("navMeetingButton");
        auto* menu = view.findChild<QPushButton*>("workspaceMenuButton");
        auto* join = view.findChild<QPushButton*>("enterMeetingButton");
        auto* input = view.findChild<QLineEdit*>("workspaceRoomEntry");
        const QFont original = QApplication::font();
        for (const bool dark : {false, true}) {
            QGuiApplication::styleHints()->setColorScheme(dark ? Qt::ColorScheme::Dark : Qt::ColorScheme::Light);
            view.refreshStyle();
            const QString prefix = dark ? "dark-" : "light-";
            for (auto size : {QSize(1280,720), QSize(1160,680), QSize(1024,640), QSize(800,480), QSize(520,460), QSize(480,340)}) {
                view.resize(size);
                snapshot(view, prefix + QString::number(size.width()));
                QCOMPARE(view.size(), size);
                QCOMPARE(menu->isVisible(), size.width() < 880);
                QCOMPARE(nav->isVisible(), size.width() >= 880);
                QVERIFY(join->isVisibleTo(&view));
                QVERIFY(input->width() > 180);
                QVERIFY(!join->geometry().intersects(input->geometry()));
                QVERIFY(view.rect().contains(join->mapTo(&view, join->rect().bottomRight())));
            }
        }
        view.resize(520,460);
        view.setActiveRoom("123456");
        view.setInvitation("234567");
        snapshot(view, "active-invitation");
        QVERIFY(view.findChild<QPushButton*>("copyMeetingLinkButton")->isVisible());
        view.setActiveRoom({});
        view.findChild<QPushButton*>("newMeetingButton")->click();
        view.resize(800, 480);
        snapshot(view, "create");
        QFont enlarged = original;
        enlarged.setPointSize(19);
        QApplication::setFont(enlarged);
        view.refreshStyle();
        snapshot(view, "large-text");
        auto* create = view.findChild<QPushButton*>("createMeetingButton");
        QVERIFY(view.rect().contains(create->mapTo(&view, create->rect().bottomRight())));
        QApplication::setFont(original);
        QGuiApplication::styleHints()->unsetColorScheme();
    }

    void accountFlow()
    {
        WorkspaceView parent(new QWidget);
        parent.resize(800, 380);
        parent.show();
        AccountDialog dialog("ws://localhost:9001", "D:/SmartMeet/smartmeet.ini", &parent);
        QSignalSpy login(&dialog, &AccountDialog::authenticateRequested);
        QSignalSpy changed(&dialog, &AccountDialog::avatarRequested);
        dialog.openAccount();
        snapshot(dialog, "login");
        auto* username = dialog.findChild<QLineEdit*>("workspaceUsername");
        auto* password = dialog.findChild<QLineEdit*>("workspacePassword");
        QCOMPARE(password->echoMode(), QLineEdit::Password);
        QVERIFY(dialog.width() <= 440);
        dialog.setAccount({}, false, "fixture");
        QCOMPARE(username->text(), "fixture");
        password->setText("sample");
        QTest::keyClick(password, Qt::Key_Return);
        QCOMPARE(login.takeFirst(), QVariantList({"fixture", "sample", false}));
        dialog.setAccount(QStringLiteral("林同学"), false);
        snapshot(dialog, "profile");
        QVERIFY(password->text().isEmpty());
        QVERIFY(!username->isVisible());
        dialog.resize(320, 460);
        QTest::qWait(30);
        auto* first = dialog.findChild<QPushButton*>("presetAvatar0");
        auto* fourth = dialog.findChild<QPushButton*>("presetAvatar3");
        QVERIFY(fourth->y() > first->y());
        fourth->click();
        QCOMPARE(changed.takeFirst().first().toString(), "preset:3");
        QVERIFY(!first->isEnabled());
        dialog.setAccount("fixture", false);
        dialog.findChild<QToolButton*>()->click();
        snapshot(dialog, "settings");
        dialog.setAccount({}, false);
        dialog.setStatus(QStringLiteral("此账号已在另一台设备登录。请先退出原设备，再重试。"));
        snapshot(dialog, "login-error");
    }
};

QTEST_MAIN(WorkspaceCheck)
#include "test_workspace.moc"
