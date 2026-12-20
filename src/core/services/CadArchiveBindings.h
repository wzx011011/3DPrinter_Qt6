#pragma once

#include <QStringList>

class ProjectService;

namespace OWzx::CadArchiveBindings {

// An explicit archive slot must still match its name. A missing slot is
// supported for legacy records only, and only for a unique object name.
inline int objectIndex(const QStringList &names, int index, const QString &name)
{
  if (index >= 0)
    return index < names.size() && names.at(index) == name ? index : -1;
  if (index != -1 || name.isEmpty())
    return -1;
  const int unique = names.indexOf(name);
  return unique >= 0 && names.lastIndexOf(name) == unique ? unique : -1;
}

// Headless project export preserves opaque script data and extension fields.
// No sandbox, script interpreter, or editor service is needed to resave it.
void attachForExport(ProjectService &project, const QString &archivePath);

} // namespace OWzx::CadArchiveBindings
