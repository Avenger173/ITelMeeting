#pragma once
#include <QString>
#include <QTextDocument>

class AssistantDocument : public QTextDocument {
public:
 explicit AssistantDocument(QObject* parent=nullptr):QTextDocument(parent){}
protected:
 QVariant loadResource(int,const QUrl&) override {return {};}
};
namespace AssistantText {
QString normalize(QString text);
QString markdown(const QString& text);
}
