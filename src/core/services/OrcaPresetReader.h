#pragma once

#include <QByteArray>
#include <QHash>
#include <QMap>
#include <QList>
#include <QString>
#include <QVariant>

namespace OWzx
{
struct OrcaPresetRecord
{
  int category;
  QString name;
  QString parent;
  QHash<QString, QVariant> values;
  // Validated embedded files only. The service assigns permanent paths.
  QMap<QString, QByteArray> bedAssets;
  QMap<QString, QString> bedSuffixes;
  QString version;
};

// Append only after the whole input is parsed. Inheritance and persistence
// belong to PresetService, so parents may appear after their children.
bool readOrcaPresets(const QString &path, QList<OrcaPresetRecord> &out);
}
