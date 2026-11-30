#include "../../apppaths.h"
#include <QCoreApplication>
#include <QDir>
#include <QSettings>
#include <QTemporaryDir>
#include <QDebug>

int main(int argc, char** argv)
{
    QCoreApplication application(argc,argv);
    QTemporaryDir sandbox(QDir(QCoreApplication::applicationDirPath()).filePath("paths-check-XXXXXX"));
    if (!sandbox.isValid()) return 2;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat,QSettings::UserScope,sandbox.path());
    QSettings::setPath(QSettings::IniFormat,QSettings::SystemScope,sandbox.path());
    const QString configurationFile=QDir(sandbox.path()).filePath("smartmeet.ini");
    QSettings configuration(configurationFile,QSettings::IniFormat);
    configuration.setValue("network/active_profile","local");
    configuration.sync();
    qputenv("SMARTMEET_CONFIG",configurationFile.toUtf8());
    if (AppPaths::configFile()!=configurationFile) return 3;
    QString error;
    if (AppPaths::recordingsDirectory(&error)!="D:/SmartMeetData/Recordings" || !error.isEmpty()) return 4;
    const QString configured=QDir(sandbox.path()).filePath("configured");
    configuration.setValue("recording/directory",configured);
    configuration.sync();
    if (AppPaths::recordingsDirectory(&error)!=configured) {
        qCritical() << "Unexpected configured directory:" << AppPaths::recordingsDirectory(&error) << "expected:" << configured << "error:" << error;
        return 5;
    }
    const QString previous=QDir(sandbox.path()).filePath("previous");
    QDir().mkpath(previous);
    QSettings preferences(QSettings::IniFormat,QSettings::UserScope,"SmartMeet","SmartMeet");
    preferences.setValue("recording/last_directory",previous);
    preferences.sync();
    if (AppPaths::recordingsDirectory(&error)!=previous) return 6;
    preferences.setValue("recording/last_directory",QDir(sandbox.path()).filePath("missing"));
    preferences.sync();
    if (AppPaths::recordingsDirectory(&error)!=configured) return 7;
    configuration.setValue("recording/directory","relative-folder");
    configuration.sync();
    if (!AppPaths::recordingsDirectory(&error).isEmpty() || error.isEmpty()) return 8;
    qInfo() << "PASS: config override, D-drive default, selected folder, missing preference and invalid directory.";
    return 0;
}
