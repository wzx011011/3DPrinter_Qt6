#include <libslic3r/Utils.hpp>

#include "RuntimeResources.h"

#include <QStandardPaths>
#include <mutex>

void OWzx::initializeEnginePaths(const QString &temporaryDir)
{
  // These strings are process-wide in libslic3r. An external G-code file
  // can be the first operation, before the first slice or any model import.
  static std::once_flag once;
  std::call_once(once, [&temporaryDir] {
    Slic3r::set_temporary_dir((temporaryDir.isEmpty() ? QDir::tempPath() : temporaryDir).toStdString());
    Slic3r::set_data_dir(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation).toStdString());
    Slic3r::set_resources_dir(runtimeResources().absolutePath().toStdString());
  });
}
