#pragma once
#include <QString>

namespace AppPaths {
QString configFile();
QString recordingsDirectory(QString* error = nullptr);
}
