#include "../../mainwindow.h"
#include "../../sharesourcedialog.h"

#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QPainter>
#include <QScreen>
#include <QSettings>
#include <QStyleHints>
#include <QTabWidget>
#include <QTest>
#include <QTextBrowser>

class MeetingCheck : public QObject {
    Q_OBJECT

    static void setMembers(MainWindow& window, int count, bool publishing)
    {
        const QStringList names{"林夏", "陈明", "周雨", "叶辰", "许嘉", "王琳"};
        window.memberStates.clear();
        window.isPublishing = publishing;
        for (int index = 0; index < count; ++index) {
            MainWindow::MemberState state;
            state.user = names[index];
            state.stream = window.roomId + "_" + state.user;
            state.host = index == 0;
            state.cohost = index == 1;
            state.pub = state.host ? publishing : index < 5;
            state.audio = index < 3;
            state.video = index < 2;
            if (state.host) window.selfStream = state.stream;
            window.memberStates.insert(state.stream, state);
        }
        window.refreshRoomUserList();
        window.refreshSelfControlActions();
    }

    static void snapshot(QWidget& widget, const QString& name)
    {
        QTest::qWait(100);
        QVERIFY(widget.grab().save("ui2-" + name + ".png"));
    }

    static void verifyControls(MainWindow& window)
    {
        auto* bar = window.findChild<QFrame*>("bottomControlFrame");
        QVERIFY(bar);
        const auto controls = bar->findChildren<QAbstractButton*>(QString(), Qt::FindDirectChildrenOnly);
        QList<QRect> occupied;
        for (auto* button : controls) {
            if (!button->isVisible()) continue;
            QVERIFY2(bar->rect().contains(button->geometry()), qPrintable(button->objectName()));
            for (const auto& rect : occupied)
                QVERIFY2(!rect.intersects(button->geometry()), qPrintable(button->objectName()));
            occupied.append(button->geometry());
        }
        QVERIFY(!occupied.empty());
        QVERIFY(window.findChild<QPushButton*>("startReceiveButton")->isVisible());
    }

private slots:
    void initTestCase()
    {
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, QCoreApplication::applicationDirPath() + "/ui2-temp");
        QSettings configuration(QCoreApplication::applicationDirPath()+"/ui2-temp/offline.ini",QSettings::IniFormat);
        configuration.setValue("ai/vision_auto_start",false);
        configuration.setValue("ai/enabled",true);
        configuration.setValue("local/media_transport","webrtc");
        configuration.sync();
        QCOMPARE(configuration.status(),QSettings::NoError);
        qputenv("SMARTMEET_CONFIG",configuration.fileName().toUtf8());
    }

    void shareSourceSelection()
    {
        const QVector<ShareSourceCandidate> candidates{
            {false,0,0,"屏幕 1 · 1920 × 1080","test"},
            {true,0,11,"窗口：课题组例会 · 研究进展汇报.pptx"},
            {true,0,12,"窗口：课题组例会 · 研究进展汇报.pptx"},
            {true,0,13,"窗口：SmartMeet · 录制回放与共享转写 · 多人讨论 · 对照实验原始数据 · 综合分析 · 2026 年 12 月"}
        };
        using Mode = ShareSourceDialog::Mode;
        ShareSourceDialog dialog(candidates,0,Mode::Start,nullptr);
        dialog.resize(460,410);
        dialog.show();
        QVERIFY(QTest::qWaitForWindowExposed(&dialog));
        auto* search = dialog.findChild<QLineEdit*>("sourceSearch");
        auto* confirm = dialog.findChild<QPushButton*>("confirmShareSource");
        auto* list = dialog.findChild<QListWidget*>("sourceList");
        auto* scope = dialog.findChild<QLabel*>("sourceScope");
        QCOMPARE(dialog.selectedIndex(),0);
        QVERIFY(scope->text().contains("整个屏幕"));
        QVERIFY(confirm->isEnabled());
        search->setText("找不到的来源");
        QVERIFY(!confirm->isEnabled());
        QCOMPARE(dialog.selectedIndex(),-1);
        search->setText("PPTX");
        QTest::keyClick(search,Qt::Key_Return);
        QVERIFY(dialog.isVisible());
        QVERIFY(list->item(0)->isHidden());
        list->setCurrentRow(2);
        QCOMPARE(dialog.selectedIndex(),2);
        QVERIFY(scope->text().contains("所选窗口"));
        search->clear();
        QTest::qWait(50);
        QCOMPARE(dialog.selectedIndex(),2);
        QVERIFY(dialog.grab().save("ui4-share.png"));
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
        QGuiApplication::styleHints()->setColorScheme(Qt::ColorScheme::Dark);
        QTest::qWait(60);
        const bool dark = dialog.grab().save("ui4-share-dark.png");
        QGuiApplication::styleHints()->unsetColorScheme();
        QVERIFY(dark);
#endif
        confirm->click();
        QCOMPARE(dialog.result(),int(QDialog::Accepted));

        ShareSourceDialog stale(candidates,-1,Mode::Switch,nullptr);
        stale.show();
        QVERIFY(!stale.findChild<QPushButton*>("confirmShareSource")->isEnabled());
        QTest::keyClick(&stale,Qt::Key_Escape);
        QCOMPARE(stale.result(),int(QDialog::Rejected));
    }

    void missingSourceDoesNotCaptureDesktop()
    {
        QVERIFY(VideoCapture::grabShareTarget(-1,{},0).isNull());
        QVERIFY(VideoCapture::grabShareTarget(0,"not-the-selected-display",0).isNull());
#ifdef Q_OS_WIN
        QWidget hidden;
        const auto windowId = quint64(hidden.winId());
        QVERIFY(windowId!=0);
        QVERIFY(VideoCapture::grabShareTarget(0,QGuiApplication::primaryScreen()->name(),windowId).isNull());
#endif
    }

    void meetingLayout()
    {
        MainWindow window;
        window.rtcEnabled = true;
        window.workspaceManaged = true;
        window.workspaceWantsMeeting = true;
        window.signalConnected = true;
        window.signalAuthed = true;
        window.meetingStopped = false;
        window.roomId = "391026";
        window.showLoginOverlay(false);
        window.resize(1160, 700);
        setMembers(window, 1, false);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        auto tool = [&window](const QString& name){ return window.findChild<QToolButton*>(name); };
        auto* start = window.findChild<QPushButton*>("startMeetingButton");
        QVERIFY(start->isVisible());
        QVERIFY(!tool("cameraButton")->isVisible());
        QCOMPARE(window.gridCount, 1);
        QVERIFY(!window.roomDock->isVisible());
        snapshot(window, "watch");
        verifyControls(window);
        tool("startRecordButton")->click();
        QVERIFY(!window.isRecording);
        QVERIFY(window.meetingNotice->isVisible());
        QVERIFY(!window.noticeFolder->isVisible());
        window.showMeetingNotice("录制已保存 · 课题组例会.mp4","D:/SmartMeetData/Recordings");
        QVERIFY(window.noticeFolder->isVisible());
        QTest::qWait(50);
        QVERIFY(window.grab().save("ui4-notice.png"));
        window.findChild<QPushButton*>("dismissNotice")->click();
        QVERIFY(!window.meetingNotice->isVisible());
        auto* more = tool("moreMenuButton")->menu();
        more->popup(window.mapToGlobal(QPoint(100,50)));
        QTRY_VERIFY(more->isVisible());
        QTest::qWait(60);
        QVERIFY(more->grab().save("ui4-menu.png"));
        QTest::keyClick(more, Qt::Key_Escape);
        QTRY_VERIFY(!more->isVisible());

        setMembers(window, 2, true);
        QCOMPARE(window.gridCount, 2);
        QTest::mouseDClick(window.remoteTiles[1].portrait,Qt::LeftButton);
        QTRY_VERIFY(window.focusMode);
        tool("returnGridButton")->click();
        QVERIFY(!window.focusMode);
        setMembers(window, 6, true);
        QCOMPARE(window.gridCount, 6);
        QVERIFY(!start->isVisible());
        QVERIFY(tool("microphoneButton")->isVisible());
        tool("microphoneButton")->click();
        QVERIFY(!window.localAudioOn);
        tool("cameraButton")->click();
        QVERIFY(!window.localVideoOn);
        QVERIFY(!tool("shareButton")->isEnabled());
        tool("cameraButton")->click();
        QVERIFY(window.localVideoOn);
        const QString speaker = "391026_陈明";
        QImage slide(640, 360, QImage::Format_RGB32);
        slide.fill(QColor("#EFF5FA"));
        QPainter painter(&slide);
        painter.setPen(QColor("#124443"));
        painter.setFont(QFont("Microsoft YaHei UI", 24));
        painter.drawText(56, 85, "本周实验进展");
        for (int index = 0; index < 6; ++index) {
            const int height = 38 + index*26;
            painter.fillRect(56+index*90, 300-height, 60, height, QColor("#29887A"));
        }
        painter.end();
        window.latestRemoteFrames.insert(speaker, slide);
        window.applyTileFrame(speaker, slide);
        tool("membersButton")->click();
        QTRY_VERIFY(window.roomDock->isVisible());
        QVERIFY(!window.roomDock->isFloating());
        QCOMPARE(window.roomUserList->count(), 6);
        QVERIFY(window.roomUserList->item(0)->text().contains("静音"));
        snapshot(window, "members");
        verifyControls(window);
        auto* detach = window.findChild<QPushButton*>("detachPanel");
        detach->click();
        QTRY_VERIFY(window.roomDock->isFloating());
        detach->click();
        QTRY_VERIFY(!window.roomDock->isFloating());
        tool("chatButton")->click();
        window.chatInputEdit->setText("下次组会继续讨论");
        auto* destination = window.findChild<QLabel*>("destinationLabel");
        QCOMPARE(destination->text(), "发给全体成员");
        const int initial = window.chatInputEdit->height();
        window.chatInputEdit->setPlainText("@AI 总结一下\n第一项\n第二项\n第三项\n第四项\n第五项");
        QCOMPARE(destination->text(), "仅发给会议助手");
        QTRY_VERIFY(window.chatInputEdit->height() > initial);
        window.chatInputEdit->setPlainText("@AI 总结一下");
        window.aiAssistantEnabled = false;
        window.sendChatButton->click();
        window.aiAssistantEnabled = true;
        QCOMPARE(window.chatInputEdit->toPlainText(),QStringLiteral("@AI 总结一下"));
        QVERIFY(window.pendingChatMessages.empty());
        window.meetingNotice->hide();
        snapshot(window, "chat");
        window.remoteTiles.at(window.streamToTile.value(speaker)).focusButton->click();
        QVERIFY(window.focusMode);
        QCOMPARE(window.focusedStream, speaker);
        tool("fullScreenButton")->click();
        QTRY_VERIFY(window.isFullScreen());
        QVERIFY(!window.roomDock->isVisible());
        window.activateWindow();
        QTRY_VERIFY(window.isActiveWindow());
        QTest::keyClick(&window, Qt::Key_Escape);
        QTRY_VERIFY(!window.isFullScreen());
        QTRY_VERIFY(window.roomDock->isVisible());
        snapshot(window, "focus");
        window.memberStates.remove(speaker);
        window.refreshRoomUserList();
        QVERIFY(!window.focusMode);
        QCOMPARE(window.gridCount, 5);
        window.openPanel(window.findChild<QWidget*>("whiteboardTab"));
        snapshot(window, "board");
        window.openPanel(window.transcriptLog->parentWidget());
        QTRY_VERIFY(window.transcriptLog->isVisible());
#if QT_VERSION >= QT_VERSION_CHECK(6, 8, 0)
        QGuiApplication::styleHints()->setColorScheme(Qt::ColorScheme::Dark);
        snapshot(window,"transcript-dark");
        QGuiApplication::styleHints()->unsetColorScheme();
#endif
        window.openPanel(window.findChild<QWidget*>("whiteboardTab"));
        window.resize(800,480);
        QTRY_VERIFY(window.roomDock->isFloating());
        window.resize(1160,700);
        QTRY_VERIFY(!window.roomDock->isFloating());
        window.roomDock->hide();
        window.resize(520,400);
        window.isRecording = true;
        window.localScreenShareOn = true;
        window.sharedRecorderState = "receiving";
        window.refreshSelfControlActions();
        for (int width : {1160,900,850,760,690,650,620,560,480}) {
            window.resize(width,400);
            QTest::qWait(40);
            verifyControls(window);
            for (int index = 0; index < window.gridCount; ++index)
                QVERIFY(!window.remoteTiles[index].nameLabel->text().isEmpty());
        }
        window.resize(520,400);
        snapshot(window, "compact");
        verifyControls(window);
        window.shareUnavailable = true;
        window.refreshSelfControlActions();
        window.showMeetingNotice("无法采集所选内容，共享已暂停。请重新选择共享内容。");
        QTest::qWait(60);
        QCOMPARE(window.findChild<QLabel*>("shareBadgeLabel")->text(),QString("共享暂停"));
        QVERIFY(!window.noticeFolder->isVisible());
        QVERIFY(window.grab().save("ui4-paused.png"));
        verifyControls(window);
        window.shareUnavailable = false;
        QVERIFY(tool("startRecordButton")->isVisible());
        QVERIFY(tool("shareButton")->isVisible());
        window.isRecording = false;
        window.localScreenShareOn = false;
        window.sharedRecorderState = "off";
        window.openPanel(window.findChild<QWidget*>("chatTab"));
        QTRY_VERIFY(window.roomDock->isFloating());
        window.close();
        QVERIFY(!window.roomDock->isVisible());
        QVERIFY(window.chatInputEdit->toPlainText().isEmpty());
        QVERIFY(!window.workspaceWantsMeeting);
    }
};

QTEST_MAIN(MeetingCheck)
#include "test_meeting.moc"
