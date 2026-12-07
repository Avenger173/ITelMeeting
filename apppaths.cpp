#include "apppaths.h"
#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QSettings>

QString AppPaths::configFile()
{
    const QString overridePath = qEnvironmentVariable("SMARTMEET_CONFIG").trimmed();
    if (!overridePath.isEmpty() && QFileInfo::exists(overridePath))
        return QDir::fromNativeSeparators(QFileInfo(overridePath).absoluteFilePath());
    const QString applicationDirectory = QCoreApplication::applicationDirPath();
    const QStringList candidates = {
        QDir(applicationDirectory).filePath("smartmeet.ini"),
        QDir::current().filePath("smartmeet.ini"),
        QDir(applicationDirectory).absoluteFilePath("../smartmeet.ini"),
        QDir(applicationDirectory).absoluteFilePath("../../smartmeet.ini")
    };
    for (const auto& candidate : candidates) {
        if (QFileInfo::exists(candidate))
            return QDir::fromNativeSeparators(QFileInfo(candidate).absoluteFilePath());
    }
    return QDir(applicationDirectory).filePath("smartmeet.ini");
}

QString AppPaths::recordingsDirectory(QString* error)
{
    if (error) error->clear();
    QSettings configuration(configFile(), QSettings::IniFormat);
    QString fallback = configuration.value("recording/directory", "D:/SmartMeetData/Recordings").toString().trimmed();
    if (fallback.isEmpty()) fallback = QStringLiteral("D:/SmartMeetData/Recordings");
    if (!QDir::isAbsolutePath(fallback)) {
        if (error) *error = QStringLiteral("录制目录需要使用绝对路径，请检查配置中的录制目录。");
        return {};
    }
    QSettings preferences(QSettings::defaultFormat(), QSettings::UserScope, "SmartMeet", "SmartMeet");
    const QString previous = preferences.value("recording/last_directory").toString().trimmed();
    return QDir::cleanPath(QDir::isAbsolutePath(previous) && QDir(previous).exists() ? previous : fallback);
}

QString AppPaths::signalUrl()
{
    QSettings settings(configFile(),QSettings::IniFormat);
    const QString configuredProfile=settings.value("network/active_profile","local").toString().trimmed();
    const QString environmentProfile=qEnvironmentVariable("SMARTMEET_PROFILE").trimmed();
    const QString profile=!environmentProfile.isEmpty()?environmentProfile:configuredProfile.isEmpty()?QStringLiteral("local"):configuredProfile;
    const QString configured=settings.value("profile."+profile+"/signal_url",settings.value("network/signal_url","ws://127.0.0.1:9001")).toString().trimmed();
    const QString environment=qEnvironmentVariable("SMARTMEET_SIGNAL_URL").trimmed();
    return environment.isEmpty()?configured:environment;
}
