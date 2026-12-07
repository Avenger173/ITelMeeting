#include "meetinginvite.h"
#include <QRegularExpression>
#include <QUrl>
#include <QUrlQuery>

bool MeetingInvite::validRoom(const QString& room){return QRegularExpression("^[0-9]{6}$").match(room).hasMatch();}
QString MeetingInvite::link(const QString& room){return validRoom(room)?QStringLiteral("smartmeet://join?room=")+room:QString();}
QString MeetingInvite::roomFromText(const QString& text)
{
 if(text.size()>2048)return {};
 const QString candidate=text.trimmed();if(validRoom(candidate))return candidate;
 const QUrl address(candidate,QUrl::StrictMode);const QUrlQuery query(address);
 if(!address.isValid()||address.scheme()!="smartmeet"||address.host()!="join"||!address.userInfo().isEmpty()||address.port()!=-1||!address.fragment().isEmpty()||(!address.path().isEmpty()&&address.path()!="/"))return {};
 const auto fields=query.queryItems();if(fields.size()!=1||fields[0].first!="room"||!validRoom(fields[0].second))return {};
 return fields[0].second;
}
