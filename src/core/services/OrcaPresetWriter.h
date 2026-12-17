#pragma once

#include <QList>
#include <QString>
#include <QVariant>

namespace OWzx
{
struct OrcaExportPreset
{
  int category;
  QString name;
  QString parent;
  QVariantHash values;
  QString version;
};

// The snapshot is already stripped of credentials and ordered parent first.
bool writeOrcaPresetBundle(const QString &path, const QList<OrcaExportPreset> &presets);
}
