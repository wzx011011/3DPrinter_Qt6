#include <libslic3r/Utils.hpp>

#include "RuntimeResources.h"

#include <QStandardPaths>
#include <mutex>

void OWzx::initializeEnginePaths()
{
  // These strings are process-wide in libslic3r. An external G-code file
  // can be the first operation, before the first slice or any model import.
  static std::once_flag once;
  std::call_once(once, [] {
    Slic3r::set_temporary_dir(QDir::tempPath().toStdString());
    Slic3r::set_data_dir(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation).toStdString());
    Slic3r::set_resources_dir(runtimeResources().absolutePath().toStdString());
  });
}
