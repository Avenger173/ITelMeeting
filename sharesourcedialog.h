#pragma once

#include <QDialog>

class QListWidget;

struct ShareSourceCandidate {
    bool isWindow = false;
    int screenIndex = 0;
    quint64 windowId = 0;
    QString label;
    QString screenName;
};

class ShareSourceDialog : public QDialog {
public:
    enum class Mode { Choose, Start, Switch };
    ShareSourceDialog(const QVector<ShareSourceCandidate>& candidates, int current, Mode mode, QWidget* parent);
    int selectedIndex() const;

private:
    QListWidget* sources;
};
