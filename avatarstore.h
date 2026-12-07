#pragma once
#include <QObject>
#include <QHash>
#include <QSet>
#include <QImage>
#include <QIcon>
#include <QJsonObject>
class QTextDocument;

class AvatarStore : public QObject {
 Q_OBJECT
public:
 static AvatarStore* instance();
 void reset(bool enabled=false);
 void enable();
 void ensure(const QString& user);
 void receive(const QJsonObject& value);
 QImage image(const QString& user,int size=32);
 QIcon icon(const QString& user,int size=32);
 QString html(QTextDocument* document,const QString& user,int size=28);
 static QImage preset(int index,int size=96);
 static QString photo(const QString& filename,QString* error);
signals:
 void needed(const QString& user);
 void changed(const QString& user);
private:
 explicit AvatarStore(QObject* parent);
 QHash<QString,QString> profiles;
 QSet<QString> requested;
 QHash<QTextDocument*,QSet<QString>> documents;
 bool active=false;
};
