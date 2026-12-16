#pragma once

#include <QColor>
#include <QIcon>

class QWidget;
class QLabel;
class QLineEdit;
class QPushButton;

namespace DesktopStyle {
enum class Symbol { Brand, Video, History, Folder, Plus, Clear, Menu, Lock, Copy, Chevron, Note,
                    Mic, Muted, CameraOff, Share, Chat, People, Effects, Record, Stop, More,
                    Sliders, Home, Assistant, Panel, Grid, Expand, Collapse, Leave };

struct Colors {
    QColor canvas, surface, text, secondary, accent, danger;
    bool highContrast = false;
    QColor tint(int percent) const;
};

Colors colors();
int bodySize();
void apply(QWidget* root);
void setupReadingPane(QWidget* root, const QSize& preferred = {});
void addClearAction(QLineEdit* field);
QIcon icon(Symbol symbol, const QColor& color);
QLabel* label(const QString& text, const char* role, QWidget* parent);
QPushButton* button(const QString& text, const char* name, const char* role, QWidget* parent);
}
