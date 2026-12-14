#include "loginvault.h"
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSaveFile>
#include <QUrl>
#ifdef Q_OS_WIN
#include <windows.h>
#include <dpapi.h>
#endif

namespace {
QByteArray binding(const QString& endpoint) {
    const auto address = QUrl(endpoint).adjusted(QUrl::NormalizePathSegments | QUrl::StripTrailingSlash).toEncoded();
    return QCryptographicHash::hash("SmartMeet.Login.v1:" + address, QCryptographicHash::Sha256);
}
bool valid(const SavedLogin& login) {
    static const QRegularExpression pattern(QStringLiteral("^[A-Z2-7]{52}$"));
    return !login.user.isEmpty() && login.user.size() <= 128 && pattern.match(login.token).hasMatch();
}
QByteArray protect(const QByteArray& input, const QByteArray& entropy, bool decrypt) {
#ifdef Q_OS_WIN
    DATA_BLOB source{DWORD(input.size()), reinterpret_cast<BYTE*>(const_cast<char*>(input.data()))};
    DATA_BLOB salt{DWORD(entropy.size()), reinterpret_cast<BYTE*>(const_cast<char*>(entropy.data()))};
    DATA_BLOB output{};
    const BOOL success = decrypt ? CryptUnprotectData(&source, nullptr, &salt, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &output)
                                : CryptProtectData(&source, L"SmartMeet login", &salt, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &output);
    if (!success) return {};
    const QByteArray result(reinterpret_cast<char*>(output.pbData), int(output.cbData));
    SecureZeroMemory(output.pbData, output.cbData);
    LocalFree(output.pbData);
    return result;
#else
    Q_UNUSED(input); Q_UNUSED(entropy); Q_UNUSED(decrypt);
    return {};
#endif
}
}

LoginVault::LoginVault(const QString& requested) {
    const QByteArray identity = (qEnvironmentVariable("USERDOMAIN") + "/" + qEnvironmentVariable("USERNAME")).toUtf8();
    const QString configured = requested.isEmpty() ? qEnvironmentVariable("SMARTMEET_ACCOUNT_CACHE_DIR").trimmed() : requested;
    directory = configured.isEmpty() ? QStringLiteral("D:/SmartMeetData/Accounts/") + QCryptographicHash::hash(identity,QCryptographicHash::Sha256).toHex().left(16) : configured;
}
QString LoginVault::filePath(const QString& endpoint) const {
    return QDir::isAbsolutePath(directory) ? QDir(directory).filePath(QString::fromLatin1(binding(endpoint).toHex()) + ".login-session") : QString();
}
SavedLogin LoginVault::load(const QString& endpoint) const {
    QFile file(filePath(endpoint));
    if (!file.open(QIODevice::ReadOnly) || file.size() > 16384) return {};
    const auto value = QJsonDocument::fromJson(protect(file.readAll(), binding(endpoint), true)).object();
    SavedLogin login{value.value("user").toString(),value.value("token").toString()};
    return value.value("version").toInt() == 1 && valid(login) ? login : SavedLogin{};
}
bool LoginVault::save(const QString& endpoint, const SavedLogin& login) const {
    if (!valid(login) || filePath(endpoint).isEmpty()) return false;
    const auto data = protect(QJsonDocument(QJsonObject{{"version",1},{"user",login.user},{"token",login.token}}).toJson(QJsonDocument::Compact),binding(endpoint),false);
    if (data.isEmpty() || !QDir().mkpath(directory)) return false;
    QSaveFile output(filePath(endpoint));
    return output.open(QIODevice::WriteOnly) && output.write(data) == data.size() && output.commit();
}
void LoginVault::clear(const QString& endpoint, const QString& expectedToken) const {
    if (expectedToken.isEmpty() || load(endpoint).token == expectedToken) QFile::remove(filePath(endpoint));
}
