#include "localvisionservice.h"
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QHostAddress>
#include <QTcpServer>
#ifdef Q_OS_WIN
#include <windows.h>
#endif

LocalVisionService::LocalVisionService(QObject* parent) : QObject(parent)
{
#ifdef Q_OS_WIN
    process.setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments* arguments){ arguments->flags |= CREATE_NO_WINDOW; });
#endif
    connect(&process,&QProcess::started,this,[this]{ emit message(QStringLiteral("本地视觉模块已自动启动，正在准备模型；无需打开终端")); });
    connect(&process,&QProcess::errorOccurred,this,[this]{ emit message(QStringLiteral("本地视觉模块未能启动，请检查随程序提供的运行环境；会议与服务器问答不受影响")); });
    connect(&process,qOverload<int,QProcess::ExitStatus>(&QProcess::finished),this,[this](int code,QProcess::ExitStatus status){
        if (code != 0 || status == QProcess::CrashExit) emit message(QStringLiteral("本地视觉模块异常退出，请查看视觉日志或重新开启效果"));
    });
}

LocalVisionService::~LocalVisionService()
{
    process.disconnect(this);
    stop();
}

QUrl LocalVisionService::start(const QString& logDirectory)
{
    if (process.state() != QProcess::NotRunning) return address;
    const QString applicationDirectory = QCoreApplication::applicationDirPath();
    const QString bundledDirectory = QDir(applicationDirectory).filePath("vision");
    QString executable = QDir(bundledDirectory).filePath("smartmeet_vision.exe");
    QString serviceDirectory;
    QStringList arguments;
    if (QFileInfo::exists(executable)) {
        serviceDirectory = bundledDirectory;
    } else if (!QFileInfo::exists(QDir(applicationDirectory).filePath("package-manifest.json"))) {
        for (const auto& origin : {applicationDirectory,QDir::currentPath()}) {
            QDir directory(origin);
            for (int depth = 0; depth < 7; ++depth) {
                const QString candidate = directory.filePath("pythonAiService");
                if (QFileInfo::exists(QDir(candidate).filePath("vision_worker.py"))) {
                    serviceDirectory = candidate;
                    break;
                }
                if (!directory.cdUp()) break;
            }
            if (!serviceDirectory.isEmpty()) break;
        }
        executable = QDir(serviceDirectory).filePath(".venv/Scripts/python.exe");
        arguments = {"-u", "-X", "utf8", QDir(serviceDirectory).filePath("vision_worker.py")};
    }
    if (serviceDirectory.isEmpty() || !QFileInfo::exists(executable) || !QDir().mkpath(logDirectory)) {
        emit message(QStringLiteral("本地视觉运行环境或日志目录不可用；会议与服务器问答仍可使用"));
        return {};
    }
    QTcpServer reservation;
    if (!reservation.listen(QHostAddress::LocalHost,0)) return {};
    const quint16 port = reservation.serverPort();
    reservation.close();
    address = QUrl(QStringLiteral("http://127.0.0.1:%1").arg(port));
    const QString prefix = QDateTime::currentDateTime().toString("yyyyMMdd-HHmmss-zzz")+QStringLiteral("-%1").arg(QCoreApplication::applicationPid());
    process.setWorkingDirectory(serviceDirectory);
    process.setStandardOutputFile(QDir(logDirectory).filePath(prefix+".out.log"));
    process.setStandardErrorFile(QDir(logDirectory).filePath(prefix+".err.log"));
    arguments << "--port" << QString::number(port);
    process.start(executable, arguments);
    return address;
}

void LocalVisionService::stop()
{
    if (process.state() == QProcess::NotRunning) return;
    process.write("stop\n");
    process.closeWriteChannel();
    if (!process.waitForFinished(5000)) {
        process.kill();
        process.waitForFinished(1000);
    }
}
