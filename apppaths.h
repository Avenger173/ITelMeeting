#pragma once
#include <QString>

namespace AppPaths {
QString configFile();
QString signalUrl();
QString recordingsDirectory(QString* error = nullptr);
}
