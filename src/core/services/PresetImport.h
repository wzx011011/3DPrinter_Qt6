#pragma once

#include <QMap>
#include <QTemporaryDir>
#include <memory>
#include <QVariant>

namespace OWzx {

// Parsed on a worker. Only the owning thread snapshots conflicts and commits.
struct PresetImport {
  struct Item {
    int category = -1;
    bool native = false;
    QString parent;
    QString vendor;
    QString settingId;
    QVariantHash values;
    QStringList assetFiles;
    QString version;
  };
  struct Existing {
    QByteArray bytes;
    QVariantHash values;
    QString parent;
  };
  QMap<QString, Item> items;
  QMap<QString, Existing> conflicts;
  bool scriptsRemoved = false;
  QString library;
  std::unique_ptr<QTemporaryDir> staging;
};

} // namespace OWzx
