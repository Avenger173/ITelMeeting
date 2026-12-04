#pragma once
#include <QObject>
#include <QProcess>
#include <QUrl>

class LocalVisionService : public QObject {
    Q_OBJECT
public:
    explicit LocalVisionService(QObject* parent = nullptr);
    ~LocalVisionService() override;
    QUrl start(const QString& logDirectory);
    void stop();
signals:
    void message(const QString& text);
private:
    QProcess process;
    QUrl address;
};
