#include "workbenchwindow.h"

#include <QApplication>

int main(int argc, char *argv[])
{
    QApplication application(argc, argv);
    application.setQuitOnLastWindowClosed(false);
    WorkbenchWindow workbench;
    QObject::connect(&application,&QCoreApplication::aboutToQuit,&workbench,&WorkbenchWindow::shutdownMeeting);
    workbench.show();
    return application.exec();
}
