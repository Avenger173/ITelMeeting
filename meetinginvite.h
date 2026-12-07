#pragma once
#include <QString>
namespace MeetingInvite {
QString roomFromText(const QString& text);
QString link(const QString& room);
bool validRoom(const QString& room);
}
