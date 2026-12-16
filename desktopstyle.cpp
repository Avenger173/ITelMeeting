#include "desktopstyle.h"

#include <QAction>
#include <QApplication>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QPushButton>
#include <QScreen>
#include <QStyleHints>
#include <QTabBar>
#include <QTabWidget>
#include <QTextBrowser>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#endif

namespace DesktopStyle {
QColor Colors::tint(int percent) const
{
    if (highContrast) return surface;
    return QColor::fromRgbF((accent.redF() * percent + surface.redF() * (100 - percent)) / 100,
                            (accent.greenF() * percent + surface.greenF() * (100 - percent)) / 100,
                            (accent.blueF() * percent + surface.blueF() * (100 - percent)) / 100);
}

Colors colors()
{
    const auto system = QApplication::palette();
#ifdef Q_OS_WIN
    HIGHCONTRASTW settings{sizeof(HIGHCONTRASTW)};
    if (SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(settings), &settings, 0)
        && (settings.dwFlags & HCF_HIGHCONTRASTON)) {
        return {system.window().color(), system.base().color(), system.text().color(),
                system.text().color(), system.link().color(), system.text().color(), true};
    }
#endif
    bool dark = system.window().color().lightness() < 128;
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
    const auto scheme = QGuiApplication::styleHints()->colorScheme();
    if (scheme != Qt::ColorScheme::Unknown) dark = scheme == Qt::ColorScheme::Dark;
#endif
    if (dark) return {"#13181D", "#1E262D", "#F1F5F6", "#B5C5CE", "#67DDCA", "#FF949D"};
    return {"#F3F5F6", "#FFFFFF", "#192329", "#485861", "#006B64", "#B22D39"};
}

int bodySize()
{
    const QFont system = QApplication::font();
    const int pixels = system.pixelSize() > 0 ? system.pixelSize() : qRound(system.pointSizeF() * 96 / 72);
    return qMax(14, pixels);
}

static QString menuRules(const Colors& theme)
{
    return QStringLiteral(R"(
        QMenu { background:%1; color:%2; border:1px solid %3; padding:5px; font-size:%4px; }
        QMenu::item { padding:7px 28px; border-radius:6px; }
        QMenu::item:selected { background:%5; color:%1; }
        QMenu::item:disabled { background:%1; color:%6; }
        QMenu::separator { height:1px; background:%3; margin:4px 9px; }
    )").arg(theme.surface.name(),theme.text.name(),(theme.highContrast ? theme.text : theme.tint(22)).name())
       .arg(bodySize()).arg(theme.accent.name(),theme.secondary.name());
}

void styleMenu(QMenu* menu)
{
    menu->setStyleSheet(menuRules(colors()));
}

void apply(QWidget* root)
{
    const auto theme = colors();
    auto palette = QApplication::palette();
    palette.setColor(QPalette::Window, theme.canvas);
    palette.setColor(QPalette::WindowText, theme.text);
    palette.setColor(QPalette::Base, theme.surface);
    palette.setColor(QPalette::Text, theme.text);
    palette.setColor(QPalette::ButtonText, theme.text);
    palette.setColor(QPalette::PlaceholderText, theme.secondary);
    palette.setColor(QPalette::Highlight, theme.accent);
    palette.setColor(QPalette::HighlightedText, theme.surface);
    root->setPalette(palette);
    const int body = bodySize();
    const QString font = QStringLiteral("QWidget {font-size:%1px;").arg(body)
#ifdef Q_OS_WIN
        + QStringLiteral("font-family:'Microsoft YaHei UI';")
#endif
        + QStringLiteral("}");
    const QString stylesheet = QStringLiteral(R"(
        QWidget#navigation, QDialog#accountDialog, QWidget#accountContent { background: %1; }
        QScrollArea, QScrollArea > QWidget, QWidget#workspaceContent, QFrame#loginCard { background: %2; border: none; }
        QFrame#loginCard QCheckBox { color:%3; spacing:7px; }
        QLabel { color: %3; background: transparent; }
        QLabel[role="secondary"], QLabel[role="hint"] { color: %4; }
        QLabel[role="error"] { color: %6; }
        QLabel[role="title"], QLabel[role="heading"], QLabel[role="brand"], QLabel[role="field"] { font-weight: 600; }
        QLabel[role="brand"] { font-family: 'Segoe UI'; font-weight: 700; }
        QFrame[role="divider"] { background: %9; border: none; }
        QLineEdit { background: %2; color: %3; placeholder-text-color: %4;
            border: 1px solid %4; border-radius: 9px; padding: 9px 12px; }
        QLineEdit:focus { border: 2px solid %5; padding: 8px 11px; }
        QPushButton, QToolButton { background: transparent; color: %3; border: 2px solid transparent;
            border-radius: 9px; padding: 7px 12px; font-weight: 500; }
        QPushButton[role="nav"] { text-align: left; padding: 9px 12px; }
        QPushButton[role="account"] { text-align: left; padding: 4px 6px; }
        QPushButton[role="icon"], QPushButton[role="avatar"] { padding: 2px; }
        QPushButton[role="avatar"] { border-radius: 22px; }
        QPushButton[role="link"] { color: %5; padding: 5px 6px; }
        QPushButton[role="danger"] { color: %6; }
        QPushButton[role="outline"] { color: %5; background: %2; border: 1px solid %9; padding: 8px 13px; }
        QPushButton:hover, QToolButton:hover { background: %7; }
        QPushButton:pressed, QPushButton[role="nav"]:checked, QPushButton[role="icon"]:checked {
            background: %8; color: %5; font-weight: 600; }
        QPushButton[role="nav"]:checked, QPushButton[role="icon"]:checked { border-left-color: %5; }
        QPushButton[role="primary"] { background: %5; color: %2; font-weight: 600; padding: 9px 18px; }
        QPushButton[role="primary"]:hover { border-color: %3; }
        QPushButton[role="primary"]:pressed { background: %3; }
        QPushButton:focus, QToolButton:focus, QPushButton[role="avatar"]:checked { border-color: %5; }
        QPushButton[role="outline"]:focus { border: 2px solid %5; padding: 7px 12px; }
        QPushButton[role="primary"]:focus { border: 2px solid %3; }
        QPushButton:disabled, QToolButton:disabled { background: %1; color: %4; }
        QScrollBar:vertical { background: transparent; width: 12px; }
        QScrollBar::handle:vertical { background: %4; border-radius: 4px; min-height: 28px; margin: 2px; }
        QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0; }
        QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical { background: transparent; }
    )").arg(theme.canvas.name(), theme.surface.name(), theme.text.name(), theme.secondary.name(),
             theme.accent.name(), theme.danger.name(), theme.tint(7).name(), theme.tint(13).name(),
             (theme.highContrast ? theme.text : theme.tint(19)).name());
    root->setStyleSheet(font + stylesheet + menuRules(theme) + QStringLiteral(R"(
        QLabel[role="title"] { font-size: %1px; }
        QLabel[role="heading"], QLabel[role="brand"] { font-size: %2px; }
        QLabel[role="hint"] { font-size: %3px; }
        QLineEdit#workspaceRoomEntry { font-size: %4px; }
    )").arg(qRound(body * 1.65)).arg(qRound(body * 1.25)).arg(body - 1).arg(body + 2));
    for (auto* action : root->findChildren<QAction*>("clearField"))
        action->setIcon(icon(Symbol::Clear, theme.secondary));
}

static void setupMessage(QMessageBox& box, const QString& title, const QString& detail)
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 6, 0)
    box.setOption(QMessageBox::Option::DontUseNativeDialog);
#endif
    box.setObjectName("desktopMessage");
    box.setWindowTitle("SmartMeet");
    box.setTextFormat(Qt::PlainText);
    box.setText(title);
    box.setInformativeText(detail);
    if (auto* message=box.findChild<QLabel*>("qt_msgbox_informativelabel"))
        message->setTextFormat(Qt::PlainText);
    box.setTextInteractionFlags(Qt::TextSelectableByMouse);
    box.setAccessibleName(title);
    const auto refresh = [&box] {
        apply(&box);
        const auto theme = colors();
        box.setStyleSheet(box.styleSheet()+QStringLiteral(R"(
            QMessageBox { background:%1; }
            QLabel#qt_msgbox_label { font-size:%2px; font-weight:600; min-width:300px; }
            QLabel#qt_msgbox_informativelabel { color:%3; padding:5px 0 12px; }
            QPushButton { min-width:60px; }
            QPushButton[role="danger"]:hover { background:%4; color:%1; }
        )").arg(theme.surface.name()).arg(qRound(bodySize()*1.25))
           .arg(theme.secondary.name(),theme.danger.name()));
    };
    refresh();
    box.ensurePolished();
    box.adjustSize();
    QObject::connect(QGuiApplication::styleHints(),&QStyleHints::colorSchemeChanged,&box,refresh);
}

bool confirm(QWidget* owner, const QString& title, const QString& detail, const QString& action, ActionType type)
{
    QMessageBox box(owner);
    box.setStandardButtons(QMessageBox::Yes | QMessageBox::No);
    auto* proceed = box.button(QMessageBox::Yes);
    proceed->setText(action);
    proceed->setProperty("role",type==ActionType::Destructive ? "danger" : "primary");
    auto* cancel = box.button(QMessageBox::No);
    cancel->setText("取消");
    cancel->setProperty("role","outline");
    box.setDefaultButton(QMessageBox::No);
    box.setEscapeButton(QMessageBox::No);
    setupMessage(box,title,detail);
    return box.exec()==QMessageBox::Yes;
}

void warning(QWidget* owner, const QString& title, const QString& detail)
{
    QMessageBox box(owner);
    box.setStandardButtons(QMessageBox::Ok);
    box.button(QMessageBox::Ok)->setText("知道了");
    box.button(QMessageBox::Ok)->setProperty("role","primary");
    setupMessage(box,title,detail);
    box.exec();
}

void setupReadingPane(QWidget* root, const QSize& preferred)
{
    root->setProperty("readingPane", true);
    root->setAttribute(Qt::WA_StyledBackground);
    for (auto* button : root->findChildren<QPushButton*>()) {
        button->setAutoDefault(false);
        button->setCursor(Qt::PointingHandCursor);
        button->setMinimumHeight(34);
    }
    for (auto* tabs : root->findChildren<QTabWidget*>()) {
        tabs->setDocumentMode(true);
        tabs->tabBar()->setExpanding(true);
        tabs->tabBar()->setUsesScrollButtons(true);
    }
    auto refresh = [root] {
        apply(root);
        const auto theme = colors();
        root->setStyleSheet(root->styleSheet() + QStringLiteral(R"(
            QWidget[readingPane="true"] { background:%1; }
            QFrame[role="sheet"] { background:%2; border-radius:12px; }
            QCheckBox { color:%3; spacing:7px; min-height:28px; }
            QTextBrowser, QTextEdit, QPlainTextEdit, QListWidget { background:%2; color:%3; border:none;
                selection-background-color:%5; selection-color:%2; placeholder-text-color:%4; padding:8px; border-radius:10px; }
            QTextEdit#promptTextEdit, QPlainTextEdit { border:1px solid %4; padding:7px 10px; }
            QTextEdit#promptTextEdit:focus, QPlainTextEdit:focus { border:2px solid %5; padding:6px 9px; }
            QPlainTextEdit:read-only { border-color:%6; }
            QListWidget { padding:4px; }
            QListWidget::item { padding:8px; border-radius:7px; border-left:3px solid transparent; }
            QListWidget::item:hover, QTabBar::tab:hover { background:%6; }
            QListWidget::item:selected { background:%7; color:%3; border-left-color:%5; }
            QTabWidget::pane, QTabBar { background:%2; border:none; }
            QTabBar::tab { color:%4; background:%2; padding:10px 9px; border-bottom:2px solid transparent; }
            QTabBar::tab:selected { color:%5; font-weight:600; border-color:%5; }
            QPushButton:checked { background:%7; color:%5; }
            QPushButton[role="primary"]:disabled { background:%7; color:%4; }
            QPushButton[role="link"]:disabled { color:%4; }
            QSplitter::handle { background:%1; }
            QSplitter::handle:hover { background:%7; }
        )").arg(theme.canvas.name(),theme.surface.name(),theme.text.name(),theme.secondary.name(),
                theme.accent.name(),theme.tint(7).name(),theme.tint(15).name()));
        for (auto* browser : root->findChildren<QTextBrowser*>()) {
            if (browser->window() != root->window()) continue;
            browser->setOpenExternalLinks(false);
            browser->setOpenLinks(false);
            browser->document()->setDocumentMargin(8);
            browser->document()->setDefaultStyleSheet(QStringLiteral(R"(
                p { margin:5px 0 9px; line-height:135%; }
                h2, h3 { margin:12px 0 6px; }
                li { margin-bottom:5px; }
                a { color:%1; }
                .meta { color:%2; font-size:%4px; }
                .speaker { color:%1; margin:16px 0 4px; font-weight:600; }
                pre, code { background-color:%3; }
            )").arg(theme.accent.name(),theme.secondary.name(),theme.tint(9).name()).arg(bodySize()-1));
        }
    };
    refresh();
    QObject::connect(QGuiApplication::styleHints(), &QStyleHints::colorSchemeChanged, root, refresh);
    if (preferred.isValid()) {
        root->setMinimumSize(440,360);
        root->resize(preferred.boundedTo(root->screen()->availableGeometry().size()-QSize(32,76)));
    }
}

void addClearAction(QLineEdit* field)
{
    auto* action = field->addAction(icon(Symbol::Clear, colors().secondary), QLineEdit::TrailingPosition);
    action->setObjectName("clearField");
    action->setText(QStringLiteral("清空输入"));
    action->setVisible(!field->text().isEmpty());
    QObject::connect(action, &QAction::triggered, field, &QLineEdit::clear);
    QObject::connect(field, &QLineEdit::textChanged, action, [action](const QString& value) {
        action->setVisible(!value.isEmpty());
    });
}

QLabel* label(const QString& text, const char* role, QWidget* parent)
{
    auto* result = new QLabel(text, parent);
    result->setProperty("role", role);
    result->setTextFormat(Qt::PlainText);
    result->setWordWrap(true);
    return result;
}

QPushButton* button(const QString& text, const char* name, const char* role, QWidget* parent)
{
    auto* result = new QPushButton(text, parent);
    result->setObjectName(name);
    result->setProperty("role", role);
    result->setCursor(Qt::PointingHandCursor);
    result->setAutoDefault(false);
    result->setMinimumSize(36, 36);
    return result;
}

QIcon icon(Symbol symbol, const QColor& color)
{
    QPixmap image(96, 96);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.scale(4, 4);
    painter.setPen(QPen(color, 1.8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    switch (symbol) {
    case Symbol::Brand:
        painter.setPen(Qt::NoPen);
        painter.setBrush(color);
        painter.drawRoundedRect(QRectF(0, 0, 24, 24), 7, 7);
        painter.setPen(QPen(colors().surface, 2.1, Qt::SolidLine, Qt::RoundCap));
        painter.drawLine(QPointF(5.5, 11), QPointF(5.5, 14));
        painter.drawLine(QPointF(8.75, 7), QPointF(8.75, 16));
        painter.drawLine(QPointF(12, 5), QPointF(12, 19));
        painter.drawLine(QPointF(15.25, 9), QPointF(15.25, 17));
        painter.drawLine(QPointF(18.5, 10), QPointF(18.5, 13));
        break;
    case Symbol::Video:
        painter.drawRoundedRect(QRectF(2, 5, 14, 14), 3, 3);
        painter.drawPolyline(QPolygonF{{16,10},{22,6.5},{22,17.5},{16,14}});
        break;
    case Symbol::History:
        painter.drawArc(QRectF(3, 3, 18, 18), 170 * 16, -330 * 16);
        painter.drawPolyline(QPolygonF{{2,6},{2.7,11},{7.5,10}});
        painter.drawPolyline(QPolygonF{{12,7},{12,12},{15.5,14}});
        break;
    case Symbol::Folder:
        painter.drawPolygon(QPolygonF{{2.5,5},{9,5},{11,7.5},{21.5,7.5},{21.5,19},{2.5,19}});
        painter.drawLine(3, 11, 21, 11);
        break;
    case Symbol::Plus:
        painter.drawLine(12, 4, 12, 20);
        painter.drawLine(4, 12, 20, 12);
        break;
    case Symbol::Clear:
        painter.drawEllipse(QRectF(2, 2, 20, 20));
        painter.drawLine(8, 8, 16, 16);
        painter.drawLine(8, 16, 16, 8);
        break;
    case Symbol::Menu:
        for (int height : {6,12,18}) painter.drawLine(3, height, 21, height);
        break;
    case Symbol::Lock:
        painter.drawRoundedRect(QRectF(5,10,14,11), 2.5, 2.5);
        painter.drawArc(QRectF(8,3,8,12), 0, 180*16);
        painter.drawLine(12,14,12,17);
        break;
    case Symbol::Copy:
        painter.drawRoundedRect(QRectF(8,8,13,13), 2, 2);
        painter.drawPolyline(QPolygonF{{5,16},{3,16},{3,3},{16,3},{16,5}});
        break;
    case Symbol::Chevron:
        painter.drawPolyline(QPolygonF{{9,5},{16,12},{9,19}});
        break;
    case Symbol::Note:
        painter.drawRoundedRect(QRectF(4,2,16,20), 3, 3);
        for (int height : {8,12,16}) painter.drawLine(8, height, height == 16 ? 12 : 16, height);
        break;
    case Symbol::Mic:
    case Symbol::Muted:
        painter.drawRoundedRect(QRectF(9,2,6,13), 3, 3);
        painter.drawArc(QRectF(5,5,14,14), 180*16, 180*16);
        painter.drawLine(12,19,12,22);
        if (symbol == Symbol::Muted) painter.drawLine(3,3,21,21);
        break;
    case Symbol::CameraOff:
        painter.drawPolyline(QPolygonF{{8,5},{16,5},{16,10},{22,7},{22,17},{19,15}});
        painter.drawPolyline(QPolygonF{{2,7},{2,19},{16,19}});
        painter.drawLine(3,3,21,21);
        break;
    case Symbol::Share:
        painter.drawRoundedRect(QRectF(2,4,20,16),3,3);
        painter.drawPolyline(QPolygonF{{8,12},{12,8},{16,12}});
        painter.drawLine(12,9,12,16);
        break;
    case Symbol::Chat:
        painter.drawPolygon(QPolygonF{{3,4},{21,4},{21,17},{10,17},{5,21},{5,17},{3,17}});
        painter.drawLine(8,9,16,9);
        painter.drawLine(8,13,13,13);
        break;
    case Symbol::People:
        painter.drawEllipse(QRectF(5,3,8,8));
        painter.drawArc(QRectF(2,14,14,12),0,180*16);
        painter.drawArc(QRectF(12,4,7,7),-70*16,140*16);
        painter.drawArc(QRectF(12,14,10,11),0,80*16);
        break;
    case Symbol::Effects:
        painter.drawPolygon(QPolygonF{{10,4},{12.5,10},{19,13},{12.5,15.5},{10,22},{7.5,15.5},{1,13},{7.5,10}});
        painter.drawLine(19,2,19,8);
        painter.drawLine(16,5,22,5);
        break;
    case Symbol::Record:
        painter.drawEllipse(QRectF(2.5,2.5,19,19));
        painter.setBrush(color);
        painter.drawEllipse(QRectF(8,8,8,8));
        break;
    case Symbol::Stop:
        painter.setBrush(color);
        painter.drawRoundedRect(QRectF(5,5,14,14),2,2);
        break;
    case Symbol::More:
        painter.setBrush(color);
        for (int center : {5,12,19}) painter.drawEllipse(QPointF(center,12),1.1,1.1);
        break;
    case Symbol::Sliders:
        for (int height : {5,12,19}) {
            const int pos = height == 12 ? 16 : 8;
            painter.drawLine(3,height,pos-2,height);
            painter.drawEllipse(QPointF(pos,height),2,2);
            painter.drawLine(pos+2,height,21,height);
        }
        break;
    case Symbol::Home:
        painter.drawPolygon(QPolygonF{{3,10},{12,3},{21,10},{21,21},{15,21},{15,14},{9,14},{9,21},{3,21}});
        break;
    case Symbol::Assistant:
        painter.drawRoundedRect(QRectF(3,7,18,14),5,5);
        painter.drawLine(12,3,12,7);
        painter.drawLine(9,13,9,15);
        painter.drawLine(15,13,15,15);
        break;
    case Symbol::Panel:
        painter.drawRoundedRect(QRectF(2,4,20,16),3,3);
        painter.drawLine(15,4,15,20);
        break;
    case Symbol::Grid:
        for (int left : {3,14}) for (int top : {3,14}) painter.drawRoundedRect(QRectF(left,top,7,7),1,1);
        break;
    case Symbol::Expand:
    case Symbol::Collapse:
        for (int turn = 0; turn < 4; ++turn) {
            painter.drawPolyline(symbol == Symbol::Expand ? QPolygonF{{3,9},{3,3},{9,3}}
                                                           : QPolygonF{{3,9},{9,9},{9,3}});
            painter.translate(24,0);
            painter.rotate(90);
        }
        break;
    case Symbol::Leave:
        painter.drawPolyline(QPolygonF{{12,3},{4,3},{4,21},{12,21}});
        painter.drawLine(10,12,22,12);
        painter.drawPolyline(QPolygonF{{17,7},{22,12},{17,17}});
        break;
    }
    painter.end();
    return QIcon(image);
}
}
