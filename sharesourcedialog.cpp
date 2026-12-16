#include "sharesourcedialog.h"
#include "desktopstyle.h"

#include <QGuiApplication>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QStyleHints>
#include <QTextDocument>
#include <QVBoxLayout>

ShareSourceDialog::ShareSourceDialog(const QVector<ShareSourceCandidate>& candidates, int current, Mode mode, QWidget* parent)
    : QDialog(parent)
{
    setObjectName("shareSourceDialog");
    setWindowTitle("SmartMeet");
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(18,16,18,16);
    layout->setSpacing(10);
    layout->addWidget(DesktopStyle::label("选择共享内容","heading",this));
    auto* search = new QLineEdit(this);
    search->setObjectName("sourceSearch");
    search->setPlaceholderText("搜索屏幕或窗口名称");
    search->setAccessibleName(search->placeholderText());
    DesktopStyle::addClearAction(search);
    layout->addWidget(search);

    sources = new QListWidget(this);
    sources->setObjectName("sourceList");
    sources->setAccessibleName("可共享的屏幕和窗口");
    sources->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    sources->setTextElideMode(Qt::ElideMiddle);
    sources->setSpacing(2);
    sources->setIconSize(QSize(22,22));
    for (const auto& candidate : candidates) {
        auto* item = new QListWidgetItem(candidate.label,sources);
        item->setData(Qt::UserRole,candidate.isWindow);
        item->setToolTip(Qt::convertFromPlainText(candidate.label));
    }
    layout->addWidget(sources,1);
    auto* empty = DesktopStyle::label("没有匹配的屏幕或窗口，请换个关键词。","secondary",this);
    empty->setAlignment(Qt::AlignCenter);
    layout->addWidget(empty,1);
    auto* scope = DesktopStyle::label({},"secondary",this);
    scope->setObjectName("sourceScope");
    layout->addWidget(scope);

    auto* actions = new QHBoxLayout;
    auto* cancel = DesktopStyle::button("取消","cancelShareSource","outline",this);
    auto* confirm = DesktopStyle::button(mode==Mode::Start ? "开始共享" : mode==Mode::Switch ? "切换共享" : "选用",
                                         "confirmShareSource","primary",this);
    actions->addStretch();
    actions->addWidget(cancel);
    actions->addWidget(confirm);
    layout->addLayout(actions);
    connect(cancel,&QPushButton::clicked,this,&QDialog::reject);
    connect(confirm,&QPushButton::clicked,this,[this] {
        if (selectedIndex()>=0) accept();
    });
    const auto updateSelection = [this,confirm,scope,mode] {
        const int index = selectedIndex();
        confirm->setEnabled(index>=0);
        if (index<0) scope->setText("请选择一项，确认后才会生效。");
        else if (mode==Mode::Choose) scope->setText("仅记住本次选择，不会开始共享。");
        else if (sources->item(index)->data(Qt::UserRole).toBool())
            scope->setText("本场成员将看到所选窗口的画面。请避免其他窗口遮挡它。");
        else scope->setText("本场成员将看到整个屏幕，包括桌面通知和其他窗口。");
    };
    connect(sources,&QListWidget::currentRowChanged,this,updateSelection);
    connect(sources,&QListWidget::itemSelectionChanged,this,updateSelection);
    connect(search,&QLineEdit::textChanged,this,[this,empty,updateSelection](const QString& value) {
        const QString filter = value.trimmed();
        int matches = 0;
        const int previous = selectedIndex();
        for (int index=0;index<sources->count();++index) {
            auto* item = sources->item(index);
            item->setHidden(!item->text().contains(filter,Qt::CaseInsensitive));
            if (!item->isHidden()) ++matches;
        }
        if (previous<0 || sources->item(previous)->isHidden()) sources->setCurrentRow(-1);
        sources->setVisible(matches>0);
        empty->setVisible(matches==0);
        updateSelection();
    });
    connect(search,&QLineEdit::returnPressed,sources,[this] { sources->setFocus(); });
    empty->setVisible(candidates.isEmpty());
    sources->setVisible(!candidates.isEmpty());
    sources->setCurrentRow(current);
    updateSelection();
    DesktopStyle::setupReadingPane(this,{534,478});
    const auto refreshIcons = [this] {
        const auto color = DesktopStyle::colors().accent;
        const auto screen = DesktopStyle::icon(DesktopStyle::Symbol::Share,color);
        const auto window = DesktopStyle::icon(DesktopStyle::Symbol::Panel,color);
        for (int index=0;index<sources->count();++index) {
            auto* item = sources->item(index);
            item->setIcon(item->data(Qt::UserRole).toBool() ? window : screen);
        }
    };
    refreshIcons();
    connect(QGuiApplication::styleHints(),&QStyleHints::colorSchemeChanged,this,refreshIcons);
}

int ShareSourceDialog::selectedIndex() const
{
    const auto* current = sources->currentItem();
    return current && !current->isHidden() && current->isSelected() ? sources->currentRow() : -1;
}
