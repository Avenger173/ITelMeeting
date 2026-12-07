#include "workbenchwindow.h"

#include <QApplication>
#include <QLocalServer>
#include <QLocalSocket>
#include <QCryptographicHash>
#include <QTimer>

int main(int argc, char *argv[])
{
    QApplication application(argc, argv);
    application.setQuitOnLastWindowClosed(false);
    QString invitation;
    for(const QString& argument:application.arguments().mid(1))if(argument.startsWith("smartmeet://",Qt::CaseInsensitive))invitation=argument;
    const QByteArray identity=(QCoreApplication::applicationDirPath()+qEnvironmentVariable("USERNAME")).toUtf8();
    const QString endpoint="SmartMeet-invite-"+QString::fromLatin1(QCryptographicHash::hash(identity,QCryptographicHash::Sha256).toHex().left(24));
    if(!invitation.isEmpty()){
        QLocalSocket existing;existing.connectToServer(endpoint);
        if(existing.waitForConnected(400)){existing.write(invitation.toUtf8()+'\n');existing.waitForBytesWritten(500);return 0;}
    }
    WorkbenchWindow workbench;
    QLocalServer invites;
    invites.setSocketOptions(QLocalServer::UserAccessOption);
    if(invites.listen(endpoint))QObject::connect(&invites,&QLocalServer::newConnection,&workbench,[&]{
        while(invites.hasPendingConnections()){
            auto* incoming=invites.nextPendingConnection();incoming->setReadBufferSize(2048);
            QObject::connect(incoming,&QLocalSocket::readyRead,&workbench,[incoming,&workbench]{
                if(incoming->canReadLine()){const QByteArray line=incoming->readLine(2048);workbench.acceptInvite(QString::fromUtf8(line).trimmed());incoming->disconnectFromServer();}
                else if(incoming->bytesAvailable()>=2048)incoming->abort();
            });
            QObject::connect(incoming,&QLocalSocket::disconnected,incoming,&QObject::deleteLater);
        }
    });
    QObject::connect(&application,&QCoreApplication::aboutToQuit,&workbench,&WorkbenchWindow::shutdownMeeting);
    workbench.show();
    if(!invitation.isEmpty())QTimer::singleShot(0,&workbench,[&workbench,invitation]{workbench.acceptInvite(invitation);});
    return application.exec();
}
