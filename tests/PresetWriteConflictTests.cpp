#include "core/services/PresetService.h"
#include "core/services/PresetImport.h"
#include "core/services/OrcaPresetWriter.h"
#include "core/services/OrcaPresetReader.h"
#include "core/FlushVolCalculator.h"

#include <QtTest>
#include <QCryptographicHash>
#include <QDirIterator>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLockFile>
#include <QSemaphore>
#include <QSet>
#include <QSettings>
#include <QTemporaryDir>
#include <future>

namespace {
constexpr auto print = PresetService::PrintCat;
constexpr auto factory = PresetService::Startup::FactoryOnly;
const QString source = QStringLiteral("Shared Y");
const QString target = QStringLiteral("Shared X");
const QString walls = QStringLiteral("wall_loops");

QMap<QString, QByteArray> filesIn(const QTemporaryDir &library)
{
  QMap<QString, QByteArray> result;
  QDirIterator entries(library.path(), QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
  while (entries.hasNext()) {
    QFile file(entries.next());
    if (!file.open(QIODevice::ReadOnly)) {
      QTest::qFail(qPrintable(file.errorString()), __FILE__, __LINE__);
      return {};
    }
    result.insert(file.fileName(), file.readAll());
  }
  return result;
}

bool writeFile(const QString &path, const QByteArray &bytes)
{
  QFile file(path);
  return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() && file.flush();
}

// Exercise the public vendor loader with the same directory layout it
// discovers in a checkout. Restore the process cwd even on a failed QVERIFY.
class VendorProfiles
{
public:
  bool prepare()
  {
    return root.isValid() && QDir().mkpath(directory.path())
        && writeFile(filePath(QStringLiteral("Creality.json")), "{}")
        && QDir::setCurrent(root.path());
  }
  ~VendorProfiles() { QDir::setCurrent(previous); }
  QString filePath(const QString &name) const { return directory.filePath(name); }

private:
  const QString previous = QDir::currentPath();
  QTemporaryDir root;
  const QDir directory{root.filePath(QStringLiteral("third_party/OrcaSlicer/resources/profiles"))};
};

bool seedParent(const QTemporaryDir &library)
{
  PresetService seed(nullptr, factory);
  seed.setUserPresetDir(library.path());
  return seed.createCustomPreset(print, source, {{walls, 3}, {"print_settings_id", source}});
}
} // namespace

class PresetWriteConflictTests : public QObject
{
  Q_OBJECT

private slots:
  void initTestCase()
  {
    // FactoryOnly plus an explicit library avoids reading an application profile.
    QVERIFY(settings.isValid());
    QCoreApplication::setOrganizationName("OWzxTests");
    QCoreApplication::setApplicationName("PresetWriteConflictTests");
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.filePath("user"));
    QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope, settings.filePath("system"));
  }

  void otherInstanceOwnsDestination()
  {
    QTemporaryDir library;
    QVERIFY(library.isValid());
    QVERIFY(seedParent(library));
    PresetService first(nullptr, factory), second(nullptr, factory);
    first.setUserPresetDir(library.path());
    second.setUserPresetDir(library.path());
    QVERIFY(first.setSelectedPresetForCategory(print, source));
    QVERIFY(second.setSelectedPresetForCategory(print, source));
    QVERIFY(first.createCustomPreset(print, target, {{walls, 7}}));
    const auto originals = filesIn(library);
    QCOMPARE(originals.size(), 2);
    QSignalSpy changed(&second, &PresetService::presetsChanged);
    for (const QString &name : {target, target.toLower()}) {
      QVERIFY(!second.renamePreset(source, name));
      QVERIFY(!second.createCustomPreset(print, name, {{walls, 6}}));
      QVERIFY(!second.deriveUserPresetFrom(source, name, {{walls, 9}}));
      QVERIFY(!second.createPresetFromBase(print, name, source, {{walls, 8}}, true));
      QCOMPARE(filesIn(library), originals);
      QVERIFY(!second.hasPreset(name));
    }
    QCOMPARE(changed.count(), 0);
    QCOMPARE(second.selectedPresetForCategory(print), source);
    QCOMPARE(second.presetValue(source, walls).toInt(), 3);
    QCOMPARE(second.presetValue(source, "print_settings_id").toString(), source);
    QCOMPARE(first.selectedPresetForCategory(print), target);
    QCOMPARE(first.presetValue(source, walls).toInt(), 3);
    QCOMPARE(first.presetValue(target, walls).toInt(), 7);
    QCOMPARE(QSettings().value("presets/selectedPrint").toString(), target);

    PresetService reopened(nullptr, factory);
    reopened.setUserPresetDir(library.path());
    QCOMPARE(reopened.presetValue(source, walls).toInt(), 3);
    QCOMPARE(reopened.presetValue(target, walls).toInt(), 7);
  }

  void occupiedFileWithoutMatchingJsonName()
  {
    QTemporaryDir library;
    QVERIFY(library.isValid());
    PresetService first(nullptr, factory), second(nullptr, factory);
    first.setUserPresetDir(library.path());
    QVERIFY(first.createCustomPreset(print, target, {{walls, 7}}));
    const auto initial = filesIn(library);
    QCOMPARE(initial.size(), 1);
    QVERIFY(writeFile(initial.firstKey(), "foreign data"));
    second.setUserPresetDir(library.path());
    QVERIFY(!second.hasPreset(target));
    QVERIFY(second.createCustomPreset(print, source, {{walls, 3}}));
    const auto originals = filesIn(library);
    QCOMPARE(originals.size(), 2);
    QVERIFY(!second.renamePreset(source, target));
    QVERIFY(!second.deriveUserPresetFrom(source, target, {}));
    QCOMPARE(filesIn(library), originals);
    QCOMPARE(second.selectedPresetForCategory(print), source);
  }

  void concurrentChildProtectsItsParent()
  {
    QTemporaryDir library;
    QVERIFY(library.isValid());
    QVERIFY(seedParent(library));
    PresetService first(nullptr, factory), second(nullptr, factory);
    first.setUserPresetDir(library.path());
    second.setUserPresetDir(library.path());
    QVERIFY(second.setSelectedPresetForCategory(print, source));
    QVERIFY(!second.hasPresetChildren(source));
    QVERIFY(first.createCustomPreset(print, target, {{"layer_height", 0.18}}, source));
    const auto originals = filesIn(library);
    QCOMPARE(originals.size(), 2);
    const QString renamed = "Moved parent";
    QSignalSpy changed(&second, &PresetService::presetsChanged);
    QVERIFY(!second.renamePreset(source, renamed));
    QVERIFY(!second.deletePreset(source));
    QVERIFY(second.hasPresetChildren(source));
    QVERIFY(!second.hasPreset(target));
    QCOMPARE(second.selectedPresetForCategory(print), source);
    QCOMPARE(second.presetValue(source, walls).toInt(), 3);
    QCOMPARE(changed.count(), 0);
    QCOMPARE(filesIn(library), originals);
    PresetService reopened(nullptr, factory);
    reopened.setUserPresetDir(library.path());
    QVERIFY(reopened.hasPreset(source));
    QVERIFY(!reopened.hasPreset(renamed));
    QCOMPARE(reopened.presetInherits(target), source);
    QCOMPARE(reopened.presetValue(target, walls).toInt(), 3);
    QVERIFY(first.detachPresetFromParent(print, target, {}));
    QVERIFY(!second.hasPresetChildren(source));
    QVERIFY(second.renamePreset(source, renamed));
    PresetService detached(nullptr, factory);
    detached.setUserPresetDir(library.path());
    QVERIFY(!detached.hasPreset(source));
    QVERIFY(detached.hasPreset(renamed));
    QVERIFY(detached.presetInherits(target).isEmpty());
    QCOMPARE(detached.presetValue(target, walls).toInt(), 3);
  }

  void staleParentCannotSeedChild_data()
  {
    QTest::addColumn<QString>("change");
    QTest::newRow("renamed") << QStringLiteral("rename");
    QTest::newRow("deleted") << QStringLiteral("delete");
    QTest::newRow("updated") << QStringLiteral("update");
  }

  void staleParentCannotSeedChild()
  {
    QFETCH(QString, change);
    QTemporaryDir library;
    QVERIFY(library.isValid());
    QVERIFY(seedParent(library));
    PresetService first(nullptr, factory), stale(nullptr, factory);
    first.setUserPresetDir(library.path());
    const QString existing = "Unrelated preset";
    const QString renamed = "Moved parent";
    QVERIFY(first.createCustomPreset(print, existing, {{walls, 2}}));
    stale.setUserPresetDir(library.path());
    QVERIFY(stale.setSelectedPresetForCategory(print, source));
    OWzx::PresetImport batch;
    batch.library = library.path();
    batch.items[source].category = print;
    batch.items[source].values.insert(walls, 8);
    batch.items[target].category = print;
    batch.items[target].native = true;
    batch.items[target].parent = source;
    QVERIFY(stale.checkPresetImport(batch));
    QVERIFY(batch.conflicts.contains(source));
    if (change == "rename")
      QVERIFY(first.renamePreset(source, renamed));
    else if (change == "delete")
      QVERIFY(first.deletePreset(source));
    else
      QVERIFY(first.mergePresetValues(source, {{walls, 7}}));
    const auto originals = filesIn(library);
    QCOMPARE(originals.size(), change == "delete" ? 1 : 2);
    QSignalSpy changed(&stale, &PresetService::presetsChanged);
    QVERIFY(!stale.createCustomPreset(print, target, {}, source));
    QVERIFY(!stale.createPresetFromBase(print, target, source, {}, false));
    QVERIFY(!stale.createPresetFromBase(print, existing, source, {}, true));
    // Skipping the conflicting parent means the incoming child needs
    // the local parent's original revision, not the imported replacement.
    QVERIFY(stale.applyPresetImport(batch, {}) < 0);
    QCOMPARE(filesIn(library), originals);
    QCOMPARE(changed.count(), 0);
    QCOMPARE(stale.selectedPresetForCategory(print), source);
    QCOMPARE(stale.presetValue(source, walls).toInt(), 3);
    QVERIFY(!stale.hasPreset(target));
    PresetService reopened(nullptr, factory);
    reopened.setUserPresetDir(library.path());
    QVERIFY(!reopened.hasPreset(target));
    QCOMPARE(reopened.hasPreset(source), change == "update");
    QCOMPARE(reopened.hasPreset(renamed), change == "rename");
    QCOMPARE(reopened.presetValue(existing, walls).toInt(), 2);
    QVERIFY(reopened.presetInherits(existing).isEmpty());
    if (change == "update")
      QCOMPARE(reopened.presetValue(source, walls).toInt(), 7);
  }

  void changedRegisteredFileReservesNameAndParent()
  {
    QTemporaryDir library;
    QVERIFY(library.isValid());
    PresetService service(nullptr, factory);
    service.setUserPresetDir(library.path());
    const QString previous = "Shared Z";
    QVERIFY(service.createCustomPreset(print, previous, {{walls, 5}}));
    const auto initial = filesIn(library);
    QCOMPARE(initial.size(), 1);
    QVERIFY(service.createCustomPreset(print, source, {{walls, 3}}));
    auto external = QJsonDocument::fromJson(initial.first()).object();
    external["name"] = target;
    const auto bytes = QJsonDocument(external).toJson();
    QCOMPARE(bytes.size(), initial.first().size());
    QVERIFY(writeFile(initial.firstKey(), bytes));
    const auto renamed = filesIn(library);
    QSignalSpy changed(&service, &PresetService::presetsChanged);
    QVERIFY(!service.createCustomPreset(print, target, {{walls, 8}}));
    QVERIFY(!service.renamePreset(source, target.toLower()));
    QCOMPARE(filesIn(library), renamed);
    external["inherits"] = source;
    QVERIFY(writeFile(initial.firstKey(), QJsonDocument(external).toJson()));
    const auto inherited = filesIn(library);
    QVERIFY(!service.deletePreset(source));
    QVERIFY(!service.renamePreset(source, "Another name"));
    QCOMPARE(filesIn(library), inherited);
    QCOMPARE(changed.count(), 0);
    QVERIFY(service.hasPreset(previous));
    QVERIFY(!service.hasPreset(target));
    PresetService reopened(nullptr, factory);
    reopened.setUserPresetDir(library.path());
    QVERIFY(!reopened.hasPreset(previous));
    QCOMPARE(reopened.presetValue(target, walls).toInt(), 5);
    QCOMPARE(reopened.presetInherits(target), source);
    QCOMPARE(reopened.presetValue(source, walls).toInt(), 3);
  }

  void childFirstBatchResolvesProposedParent()
  {
    QTemporaryDir library;
    QVERIFY(library.isValid());
    PresetService service(nullptr, factory);
    service.setUserPresetDir(library.path());
    QVERIFY(service.savePresetBatch({{print, target, {{"layer_height", 0.18}}, source, false, source},
                                     {print, source, {{walls, 4}}, {}}}));
    QCOMPARE(service.presetValue(target, walls).toInt(), 4);
    QVERIFY(service.savePresetBatch({{print, target, {{"layer_height", 0.22}}, source, true},
                                     {print, source, {{walls, 6}}, {}, true}}));
    const auto originals = filesIn(library);
    QCOMPARE(originals.size(), 2);
    QVERIFY(!service.savePresetBatch({{print, target, {}, source, true},
                                      {print, source, {}, target, true}}));
    QCOMPARE(filesIn(library), originals);
    PresetService reopened(nullptr, factory);
    reopened.setUserPresetDir(library.path());
    QCOMPARE(reopened.presetInherits(target), source);
    QCOMPARE(reopened.presetValue(source, walls).toInt(), 6);
    QCOMPARE(reopened.presetValue(target, walls).toInt(), 6);
    QCOMPARE(reopened.presetValue(target, "layer_height").toDouble(), 0.22);
  }

  void importedChildUsesCommittedParent()
  {
    QTemporaryDir library;
    QVERIFY(library.isValid());
    PresetService service(nullptr, factory);
    service.setUserPresetDir(library.path());
    // X sorts before Y in the import map.
    OWzx::PresetImport batch;
    batch.library = library.path();
    batch.items[target].category = print;
    batch.items[target].native = true;
    batch.items[target].parent = source;
    batch.items[source].category = print;
    batch.items[source].values.insert(walls, 4);
    QVERIFY(service.checkPresetImport(batch));
    QCOMPARE(service.applyPresetImport(batch, {}), 2);
    const QString extra = "Skipped parent child";
    OWzx::PresetImport skipped;
    skipped.library = library.path();
    skipped.items[source].category = print;
    skipped.items[source].values.insert(walls, 9);
    skipped.items[extra].category = print;
    skipped.items[extra].native = true;
    skipped.items[extra].parent = source;
    QVERIFY(service.checkPresetImport(skipped));
    QCOMPARE(service.applyPresetImport(skipped, {}), 1);
    PresetService reopened(nullptr, factory);
    reopened.setUserPresetDir(library.path());
    QCOMPARE(reopened.presetValue(source, walls).toInt(), 4);
    for (const auto &child : {target, extra}) {
      QCOMPARE(reopened.presetInherits(child), source);
      QCOMPARE(reopened.presetValue(child, walls).toInt(), 4);
    }
  }

  void legacyPrinterBundlePreservesParentAfterReopen()
  {
    constexpr auto printer = PresetService::PrinterCat;
    QTemporaryDir restored;
    QVERIFY(restored.isValid());
    {
      QTemporaryDir legacy, library, bundle;
      QVERIFY(legacy.isValid() && library.isValid() && bundle.isValid());
      const QByteArray ini = "[preset]\nname=" + source.toUtf8()
          + "\ncategory=printer\nversion=2.4.1.0\n[values]\nprintable_height=216\nnozzle_diameter=0.4\n";
      QVERIFY(writeFile(legacy.filePath("printer.ini"), ini));
      PresetService writer(nullptr, factory);
      writer.setUserPresetDir(library.path());
      QCOMPARE(writer.importBundleIni(legacy.path()), 1);
      QCOMPARE(writer.presetCategory(source), int(printer));
      QVERIFY(writer.createCustomPreset(printer, target, {{"nozzle_diameter", 0.6}}, source));
      QCOMPARE(writer.exportBundleIni(bundle.path(), {target, source}), 2);

      const auto files = filesIn(bundle);
      QCOMPARE(files.size(), 3);
      const auto index = QJsonDocument::fromJson(files.value(bundle.filePath("index.json"))).object();
      QCOMPARE(index.value("kind").toString(), QStringLiteral("owzx-preset-bundle-dir"));
      QCOMPARE(index.value("version").toString(), QStringLiteral("1.0"));
      QSet<QString> remaining{source, target};
      for (const auto &value : index.value("presets").toArray()) {
        const auto entry = value.toObject();
        const auto name = entry.value("name").toString();
        QVERIFY(remaining.remove(name));
        QCOMPARE(entry.value("category").toInt(-1), int(printer));
        const auto path = entry.value("file").toString();
        QVERIFY(path.startsWith("printer/") && path.endsWith(".json"));
        const auto preset = QJsonDocument::fromJson(files.value(bundle.filePath(path))).object();
        QCOMPARE(preset.value("name").toString(), name);
        QCOMPARE(preset.value("version").toString(), QStringLiteral("2.4.1.0"));
        QCOMPARE(preset.value("from").toString(), QStringLiteral("User"));
        QCOMPARE(preset.value("type").toString(), QStringLiteral("machine"));
        // OWzx directory backups retain this compatibility header.
        QCOMPARE(preset.value("is_custom").toString(), QStringLiteral("1"));
        QCOMPARE(preset.value("inherits").toString(), name == target ? source : QString{});
        QCOMPARE(preset.value("printable_height").toVariant().toInt(), 216);
        QCOMPARE(preset.value("nozzle_diameter").toVariant().toDouble(), name == target ? 0.6 : 0.4);
      }
      QVERIFY(remaining.isEmpty());

      PresetService reader(nullptr, factory);
      reader.setUserPresetDir(restored.path());
      QCOMPARE(reader.importBundleIni(bundle.path()), 2);
      QCOMPARE(reader.presetInherits(target), source);
      const auto values = reader.presetValues(target);
      QVERIFY(!values.contains("is_custom"));
      QVERIFY(!values.contains("inherits"));
    }

    PresetService reopened(nullptr, factory);
    reopened.setUserPresetDir(restored.path());
    QCOMPARE(reopened.presetInherits(target), source);
    QCOMPARE(reopened.presetValue(source, "nozzle_diameter").toDouble(), 0.4);
    QCOMPARE(reopened.presetValue(target, "nozzle_diameter").toDouble(), 0.6);
    QCOMPARE(reopened.presetValue(target, "printable_height").toInt(), 216);
    QVERIFY(!reopened.deletePreset(source));
  }

  void staleUpdateCannotReplaceOrResurrectOriginal()
  {
    QTemporaryDir library;
    QVERIFY(library.isValid());
    PresetService first(nullptr, factory), stale(nullptr, factory);
    first.setUserPresetDir(library.path());
    const auto base = first.defaultPresetForCategory(print);
    QVERIFY(first.createCustomPreset(print, source, {{walls, 3}}, base));
    stale.setUserPresetDir(library.path());
    const auto loaded = stale.presetValues(source);
    QSignalSpy changed(&stale, &PresetService::presetsChanged);
    QVERIFY(first.overwriteUserPreset(print, source, {{walls, 7}}));
    const auto originals = filesIn(library);
    QCOMPARE(originals.size(), 1);
    QVERIFY(!stale.savePresetValues(source, {{walls, 4}}));
    QVERIFY(!stale.overwriteUserPreset(print, source, {{walls, 5}}));
    QVERIFY(!stale.createPresetFromBase(print, source, base, {{walls, 5}}, true));
    QVERIFY(!stale.mergePresetValues(source, {{walls, 5}}));
    QVERIFY(!stale.detachPresetFromParent(print, source, {{walls, 5}}));
    QVERIFY(!stale.renamePreset(source, target));
    QVERIFY(!stale.deletePreset(source));
    OWzx::PresetImport batch;
    batch.library = library.path();
    batch.items[source].category = print;
    batch.items[source].values.insert(walls, 8);
    QVERIFY(!stale.checkPresetImport(batch));
    QCOMPARE(filesIn(library), originals);
    QVERIFY(first.deletePreset(source));
    QVERIFY(!stale.savePresetValues(source, {{walls, 6}}));
    QVERIFY(!stale.renamePreset(source, target));
    QVERIFY(filesIn(library).isEmpty());
    QCOMPARE(stale.presetValues(source), loaded);
    QCOMPARE(stale.presetInherits(source), base);
    QCOMPARE(changed.count(), 0);
  }

  void replacementImportRechecksApprovedRevision()
  {
    QTemporaryDir library;
    QVERIFY(library.isValid());
    PresetService service(nullptr, factory);
    service.setUserPresetDir(library.path());
    QVERIFY(service.createCustomPreset(print, source, {{walls, 3}}));
    OWzx::PresetImport batch;
    batch.library = library.path();
    batch.items[source].category = print;
    batch.items[source].values.insert(walls, 8);
    QVERIFY(service.checkPresetImport(batch));
    QVERIFY(batch.conflicts.contains(source));
    const auto original = filesIn(library);
    QCOMPARE(original.size(), 1);
    const QByteArray external = original.first() + '\n';
    QVERIFY(writeFile(original.firstKey(), external));
    QVERIFY(service.applyPresetImport(batch, {source}) < 0);
    QCOMPARE(filesIn(library).value(original.firstKey()), external);
    QCOMPARE(service.presetValue(source, walls).toInt(), 3);
    QVERIFY(writeFile(original.firstKey(), original.first()));
    QCOMPARE(service.applyPresetImport(batch, {source}), 1);
    QCOMPARE(service.presetValue(source, walls).toInt(), 8);
    QVERIFY(service.mergePresetValues(source, {{walls, 9}}));
  }

  void lockAndExternalEditProtectCurrentFile()
  {
    QTemporaryDir library;
    QVERIFY(library.isValid());
    PresetService service(nullptr, factory);
    service.setUserPresetDir(library.path());
    QVERIFY(service.createCustomPreset(print, source, {{walls, 3}}));
    const auto originals = filesIn(library);
    QCOMPARE(originals.size(), 1);
    QSignalSpy changed(&service, &PresetService::presetsChanged);
    QLockFile otherWriter(library.filePath(".preset-save.json.lock"));
    QVERIFY(otherWriter.tryLock());
    QVERIFY(!service.renamePreset(source, target));
    QVERIFY(!service.mergePresetValues(source, {{walls, 5}}));
    QVERIFY(!service.deriveUserPresetFrom(source, target, {}));
    const auto bytes = originals.first() + '\n';
    QVERIFY(writeFile(originals.firstKey(), bytes));
    otherWriter.unlock();
    // Same JSON name and values, different bytes. No implicit replacement.
    QVERIFY(!service.renamePreset(source, target));
    QVERIFY(!service.savePresetValues(source, {{walls, 6}}));
    const auto current = filesIn(library);
    QCOMPARE(current.size(), 1);
    QCOMPARE(current.value(originals.firstKey()), bytes);
    QCOMPARE(service.selectedPresetForCategory(print), source);
    QCOMPARE(service.presetValue(source, walls).toInt(), 3);
    QCOMPARE(changed.count(), 0);
    QVERIFY(writeFile(originals.firstKey(), originals.first()));
    QVERIFY(service.savePresetValues(source, {{walls, 5}}));
    QVERIFY(service.renamePreset(source, source.toLower()));
    QVERIFY(service.mergePresetValues(source.toLower(), {{walls, 6}}));
    QCOMPARE(changed.count(), 3);
    QCOMPARE(service.selectedPresetForCategory(print), source.toLower());
    QCOMPARE(filesIn(library).size(), 1);
    PresetService reopened(nullptr, factory);
    reopened.setUserPresetDir(library.path());
    QVERIFY(!reopened.hasPreset(source));
    QCOMPARE(reopened.presetValue(source.toLower(), walls).toInt(), 6);
  }

  void sameFileRenameAndLegacyCollision()
  {
    QTemporaryDir library;
    QVERIFY(library.isValid());
    PresetService writer(nullptr, factory);
    writer.setUserPresetDir(library.path());
    QVERIFY(writer.createCustomPreset(print, target, {{walls, 3}}));
    const auto originals = filesIn(library);
    QCOMPARE(originals.size(), 1);
    auto document = QJsonDocument::fromJson(originals.first()).object();
    document["name"] = source;
    QVERIFY(writeFile(originals.firstKey(), QJsonDocument(document).toJson()));
    // The loaded name can differ from the disk leaf after an import.
    // Saving it under its own leaf must not remove the rewritten file.
    PresetService service(nullptr, factory);
    service.setUserPresetDir(library.path());
    QVERIFY(service.renamePreset(source, target));
    QVERIFY(service.savePresetValues(target, {{walls, 4}}));
    const auto legacy = library.filePath("process/" + target + ".json");
    const QByteArray unrelated = R"({"name":"Different owner","wall_loops":11})";
    QVERIFY(writeFile(legacy, unrelated));
    QVERIFY(service.renamePreset(target, source));
    const auto saved = filesIn(library);
    QCOMPARE(saved.value(legacy), unrelated);
    QCOMPARE(saved.size(), 2);
    PresetService reopened(nullptr, factory);
    reopened.setUserPresetDir(library.path());
    QCOMPARE(reopened.presetValue(source, walls).toInt(), 4);
    QCOMPARE(reopened.presetValue("Different owner", walls).toInt(), 11);
    QVERIFY(!reopened.hasPreset(target));
  }

  void interruptedRenameRestoresLoadedLeaf()
  {
    QTemporaryDir library;
    QVERIFY(library.isValid());
    const auto leaf = QStringLiteral("legacy.json");
    const auto path = library.filePath("process/" + leaf);
    QVERIFY(QDir().mkpath(QFileInfo(path).absolutePath()));
    const QByteArray before = R"({"name":"Shared Y","wall_loops":3,"print_settings_id":"Shared Y"})";
    QVERIFY(writeFile(path, before));
    PresetService service(nullptr, factory);
    service.setUserPresetDir(library.path());
    QVERIFY(service.renamePreset(source, target));
    QCOMPARE(service.presetValue(target, "print_settings_id").toString(), target);
    const auto after = filesIn(library);
    QCOMPARE(after.size(), 1);
    QVERIFY(!after.contains(path));
    // Simulate an interruption after the source removal and before journal removal.
    const auto hash = [](const QByteArray &bytes) {
      return QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
    };
    QJsonArray changes{
        QJsonObject{{"category", print}, {"name", target}, {"original", ""},
                    {"publishedSha256", hash(after.first())}},
        QJsonObject{{"category", print}, {"name", source}, {"original", QString::fromLatin1(before.toBase64())},
                    {"publishedSha256", hash({})}, {"removed", true}, {"leaf", leaf}}};
    const auto journal = library.filePath(".preset-save.json");
    QVERIFY(writeFile(journal, QJsonDocument(QJsonObject{{"version", 2}, {"presets", changes}}).toJson()));
    PresetService reopened(nullptr, factory);
    reopened.setUserPresetDir(library.path());
    const auto restored = filesIn(library);
    QCOMPARE(restored.size(), 1);
    QCOMPARE(restored.value(path), before);
    QVERIFY(!reopened.hasPreset(target));
    QCOMPARE(reopened.presetValue(source, walls).toInt(), 3);
    QVERIFY(reopened.mergePresetValues(source, {{walls, 4}}));
    QCOMPARE(filesIn(library).keys(), QStringList{path});
  }

  void staleFilamentLeavesEntireMatrixUnchanged()
  {
    QTemporaryDir library;
    QVERIFY(library.isValid());
    constexpr auto filament = PresetService::FilamentCat;
    PresetService service(nullptr, factory), other(nullptr, factory);
    service.setUserPresetDir(library.path());
    QVERIFY(service.savePresetBatch({{filament, source, {{"nozzle_temperature", 200}}, {}},
                                     {filament, target, {{"nozzle_temperature", 205}}, {}}}));
    other.setUserPresetDir(library.path());
    QVERIFY(other.mergePresetValues(target, {{"nozzle_temperature", 220}}));
    const auto originals = filesIn(library);
    QCOMPARE(originals.size(), 2);
    const auto matrix = service.calculateFlushMatrix();
    QSignalSpy changed(&service, &PresetService::presetsChanged);
    QVERIFY(!service.saveFlushVolumes(QList<QList<double>>{{0, 99}, {121, 0}}));
    QCOMPARE(filesIn(library), originals);
    QCOMPARE(service.calculateFlushMatrix(), matrix);
    QVERIFY(!service.presetValues(source).contains("flush_volumes_matrix"));
    QCOMPARE(changed.count(), 0);
  }

  void failedBatchKeepsRevisionForRetry()
  {
    QTemporaryDir library;
    QVERIFY(library.isValid());
    PresetService service(nullptr, factory);
    service.setUserPresetDir(library.path());
    QVERIFY(service.createCustomPreset(print, source, {{walls, 3}}));
    const QString blocker = library.filePath("filament");
    QVERIFY(writeFile(blocker, "not a directory"));
    const auto originals = filesIn(library);
    QCOMPARE(originals.size(), 2);
    const QList<PresetService::PresetSaveRequest> batch{
        {print, source, {{walls, 7}}, {}, true},
        {PresetService::FilamentCat, target, {{"filament_type", "PLA"}}, {}}};
    QSignalSpy changed(&service, &PresetService::presetsChanged);
    QVERIFY(!service.savePresetBatch(batch));
    QCOMPARE(filesIn(library), originals);
    QCOMPARE(service.presetValue(source, walls).toInt(), 3);
    QVERIFY(!service.hasPreset(target));
    QCOMPARE(changed.count(), 0);
    QVERIFY(QFile::remove(blocker));
    QVERIFY(service.savePresetBatch(batch));
    QVERIFY(service.savePresetValues(source, {{walls, 8}}));
    QCOMPARE(filesIn(library).size(), 2);
  }

  void simultaneousCreatorsHaveOneWinner_data()
  {
    QTest::addColumn<bool>("derive");
    QTest::newRow("batch") << false;
    QTest::newRow("derive") << true;
  }

  void simultaneousCreatorsHaveOneWinner()
  {
    QFETCH(bool, derive);
    QTemporaryDir library;
    QVERIFY(library.isValid());
    const auto root = library.path();
    QSemaphore ready, start;
    const auto create = [&](int count) {
      PresetService service(nullptr, factory);
      service.setUserPresetDir(root);
      ready.release();
      if (!start.tryAcquire(1, 30000))
        return -1;
      const bool saved = derive
          ? service.deriveUserPresetFrom(service.defaultPresetForCategory(print), target, {{walls, count}})
          : service.savePresetBatch({{print, target, {{walls, count}}, {}}});
      if (service.hasPreset(target) != saved)
        return -1;
      return saved ? count : 0;
    };
    auto first = std::async(std::launch::async, create, 3);
    auto second = std::async(std::launch::async, create, 7);
    const bool bothReady = ready.tryAcquire(2, 30000);
    start.release(2);
    const int a = first.get(), b = second.get();
    QVERIFY(bothReady);
    QVERIFY((a == 3 && b == 0) || (a == 0 && b == 7));
    QCOMPARE(filesIn(library).size(), 1);
    PresetService reopened(nullptr, factory);
    reopened.setUserPresetDir(library.path());
    QCOMPARE(reopened.presetValue(target, walls).toInt(), a + b);
  }

  void cyclicInheritsDoesNotOverflowStack()
  {
    VendorProfiles profiles;
    QVERIFY(profiles.prepare());
    const QString vendorDir = profiles.filePath(QStringLiteral("CycleVendor/process"));
    QVERIFY(QDir().mkpath(vendorDir));

    const QByteArray indexJson = QJsonDocument(QJsonObject{
        {QStringLiteral("name"), QStringLiteral("CycleVendor")},
        {QStringLiteral("version"), QStringLiteral("1.0.0")},
        {QStringLiteral("process_list"), QJsonArray{
            QJsonObject{{QStringLiteral("name"), QStringLiteral("CycleA")},
                        {QStringLiteral("sub_path"), QStringLiteral("process/CycleA.json")}},
            QJsonObject{{QStringLiteral("name"), QStringLiteral("CycleB")},
                        {QStringLiteral("sub_path"), QStringLiteral("process/CycleB.json")}},
            QJsonObject{{QStringLiteral("name"), QStringLiteral("SelfCycle")},
                        {QStringLiteral("sub_path"), QStringLiteral("process/SelfCycle.json")}},
        }},
    }).toJson(QJsonDocument::Compact);
    QVERIFY(writeFile(profiles.filePath(QStringLiteral("CycleVendor.json")), indexJson));

    const QByteArray cycleA = QJsonDocument(QJsonObject{
        {QStringLiteral("type"), QStringLiteral("process")},
        {QStringLiteral("name"), QStringLiteral("CycleA")},
        {QStringLiteral("instantiation"), QStringLiteral("true")},
        {QStringLiteral("inherits"), QStringLiteral("CycleB")},
        {QStringLiteral("wall_loops"), QStringLiteral("4")},
        {QStringLiteral("top_shell_layers"), QStringLiteral("4")},
    }).toJson(QJsonDocument::Compact);
    const QByteArray cycleB = QJsonDocument(QJsonObject{
        {QStringLiteral("type"), QStringLiteral("process")},
        {QStringLiteral("name"), QStringLiteral("CycleB")},
        {QStringLiteral("instantiation"), QStringLiteral("true")},
        {QStringLiteral("inherits"), QStringLiteral("CycleA")},
        {QStringLiteral("layer_height"), QStringLiteral("0.2")},
    }).toJson(QJsonDocument::Compact);
    const QByteArray selfCycle = QJsonDocument(QJsonObject{
        {QStringLiteral("type"), QStringLiteral("process")},
        {QStringLiteral("name"), QStringLiteral("SelfCycle")},
        {QStringLiteral("instantiation"), QStringLiteral("true")},
        {QStringLiteral("inherits"), QStringLiteral("SelfCycle")},
        {QStringLiteral("wall_loops"), QStringLiteral("5")},
        {QStringLiteral("top_shell_layers"), QStringLiteral("5")},
    }).toJson(QJsonDocument::Compact);
    QVERIFY(writeFile(vendorDir + QStringLiteral("/CycleA.json"), cycleA));
    QVERIFY(writeFile(vendorDir + QStringLiteral("/CycleB.json"), cycleB));
    QVERIFY(writeFile(vendorDir + QStringLiteral("/SelfCycle.json"), selfCycle));

    PresetService service(nullptr, factory);
    QVERIFY(service.loadVendor(QStringLiteral("CycleVendor")));
    for (const auto *name : {"CycleA", "CycleB", "SelfCycle"})
      QVERIFY(service.isBuiltinPreset(QString::fromLatin1(name)));
    // The factory print policy sets the wall count even for vendor presets.
    // A value outside that policy must survive the cycle cut on each preset.
    QCOMPARE(service.presetValue(QStringLiteral("CycleA"), walls).toInt(), 2);
    QCOMPARE(service.presetValue(QStringLiteral("SelfCycle"), walls).toInt(), 2);
    const auto shells = QStringLiteral("top_shell_layers");
    QCOMPARE(service.presetValue(QStringLiteral("CycleA"), shells).toInt(), 4);
    QCOMPARE(service.presetValue(QStringLiteral("SelfCycle"), shells).toInt(), 5);
  }

  void vendorStringValuesAndRenamedFromAliases()
  {
    VendorProfiles profiles;
    QTemporaryDir library;
    QVERIFY(profiles.prepare() && library.isValid());
    QVERIFY(QDir().mkpath(profiles.filePath(QStringLiteral("AliasVendor/machine"))));
    QVERIFY(QDir().mkpath(profiles.filePath(QStringLiteral("AliasVendor/filament"))));

    const QByteArray indexJson = QJsonDocument(QJsonObject{
        {QStringLiteral("name"), QStringLiteral("AliasVendor")},
        {QStringLiteral("version"), QStringLiteral("1.0.0")},
        {QStringLiteral("machine_list"), QJsonArray{
            QJsonObject{{QStringLiteral("name"), QStringLiteral("NewPrinter")},
                        {QStringLiteral("sub_path"), QStringLiteral("machine/NewPrinter.json")}},
        }},
        {QStringLiteral("filament_list"), QJsonArray{
            QJsonObject{{QStringLiteral("name"), QStringLiteral("BaseFilament")},
                        {QStringLiteral("sub_path"), QStringLiteral("filament/BaseFilament.json")}},
            QJsonObject{{QStringLiteral("name"), QStringLiteral("NewFilament")},
                        {QStringLiteral("sub_path"), QStringLiteral("filament/NewFilament.json")}},
        }},
    }).toJson(QJsonDocument::Compact);
    QVERIFY(writeFile(profiles.filePath(QStringLiteral("AliasVendor.json")), indexJson));

    const QByteArray printerJson = QJsonDocument(QJsonObject{
        {QStringLiteral("type"), QStringLiteral("machine")},
        {QStringLiteral("name"), QStringLiteral("NewPrinter")},
        {QStringLiteral("renamed_from"), QStringLiteral("OldPrinter")},
        {QStringLiteral("instantiation"), QStringLiteral("true")},
        {QStringLiteral("nozzle_diameter"), QJsonArray{QStringLiteral("0.4")}},
    }).toJson(QJsonDocument::Compact);
    const QByteArray baseFilJson = QJsonDocument(QJsonObject{
        {QStringLiteral("type"), QStringLiteral("filament")},
        {QStringLiteral("name"), QStringLiteral("BaseFilament")},
        {QStringLiteral("instantiation"), QStringLiteral("true")},
        {QStringLiteral("filament_type"), QStringLiteral("PLA")},
        {QStringLiteral("nozzle_temperature"), QStringLiteral("210")},
    }).toJson(QJsonDocument::Compact);
    const QByteArray filJson = QJsonDocument(QJsonObject{
        {QStringLiteral("type"), QStringLiteral("filament")},
        {QStringLiteral("name"), QStringLiteral("NewFilament")},
        {QStringLiteral("renamed_from"), QStringLiteral("OldFilament")},
        {QStringLiteral("inherits"), QStringLiteral("BaseFilament")},
        {QStringLiteral("instantiation"), QStringLiteral("true")},
        {QStringLiteral("filament_id"), QStringLiteral("3301010335")},
        {QStringLiteral("custom_code"), QStringLiteral("00123")},
        {QStringLiteral("custom_note"), QStringLiteral("inf")},
        {QStringLiteral("compatible_printers"), QJsonArray{QStringLiteral("NewPrinter")}},
    }).toJson(QJsonDocument::Compact);
    QVERIFY(writeFile(profiles.filePath(QStringLiteral("AliasVendor/machine/NewPrinter.json")), printerJson));
    QVERIFY(writeFile(profiles.filePath(QStringLiteral("AliasVendor/filament/BaseFilament.json")), baseFilJson));
    QVERIFY(writeFile(profiles.filePath(QStringLiteral("AliasVendor/filament/NewFilament.json")), filJson));

    PresetService service(nullptr, factory);
    service.setUserPresetDir(library.path());
    QVERIFY(service.loadVendor(QStringLiteral("AliasVendor")));
    for (const auto *name : {"NewPrinter", "BaseFilament", "NewFilament"})
      QVERIFY(service.isBuiltinPreset(QString::fromLatin1(name)));

    // String preservation: 10-digit filament_id, leading-zero code, non-finite "inf".
    const QVariant idVal = service.presetValue(QStringLiteral("NewFilament"), QStringLiteral("filament_id"));
    QCOMPARE(idVal.typeId(), int(QMetaType::QString));
    QCOMPARE(idVal.toString(), QStringLiteral("3301010335"));
    const QVariant codeVal = service.presetValue(QStringLiteral("NewFilament"), QStringLiteral("custom_code"));
    QCOMPARE(codeVal.typeId(), int(QMetaType::QString));
    QCOMPARE(codeVal.toString(), QStringLiteral("00123"));
    const QVariant noteVal = service.presetValue(QStringLiteral("NewFilament"), QStringLiteral("custom_note"));
    QCOMPARE(noteVal.typeId(), int(QMetaType::QString));
    QCOMPARE(noteVal.toString(), QStringLiteral("inf"));

    // renamed_from alias resolution across core PresetService queries.
    QVERIFY(service.isBuiltinPreset(QStringLiteral("OldFilament")));
    QVERIFY(service.isPresetCompatibleWithPrinter(
        PresetService::FilamentCat, QStringLiteral("OldFilament"), QStringLiteral("OldPrinter")));
    QVERIFY(service.presetCompatibilityMessage(
        PresetService::FilamentCat, QStringLiteral("OldFilament"), QStringLiteral("OldPrinter")).isEmpty());
    QVERIFY(!service.presetActionBlocker(
        PresetService::FilamentCat, QStringLiteral("OldFilament"), QStringLiteral("delete")).isEmpty());
    QCOMPARE(service.presetInherits(QStringLiteral("OldFilament")), QStringLiteral("BaseFilament"));
    QCOMPARE(service.presetSystemValues(QStringLiteral("OldFilament"))
                 .value(QStringLiteral("nozzle_temperature")).toInt(),
             210);
  }

  void sameNameCrossCategoryBundleExport()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString sharedName = QStringLiteral("Shared Custom Name");
    const QList<OWzx::OrcaExportPreset> presets{
        {PresetService::PrinterCat, sharedName, QString(),
         {{QStringLiteral("printable_height"), 250},
          {QStringLiteral("nozzle_diameter"), QVariantList{0.4}}},
         QStringLiteral("2.4.0.0")},
        {PresetService::PrintCat, sharedName, QString(),
         {{QStringLiteral("layer_height"), 0.2},
          {QStringLiteral("wall_loops"), 3}},
         QStringLiteral("2.4.0.0")},
    };
    const QString bundlePath = dir.filePath(QStringLiteral("same_name.orca_bundle"));
    QVERIFY(OWzx::writeOrcaPresetBundle(bundlePath, presets));
    QList<OWzx::OrcaPresetRecord> records;
    QVERIFY(OWzx::readOrcaPresets(bundlePath, records));
    QCOMPARE(records.size(), 2);
    QSet<int> categories;
    for (const auto &rec : records) {
      QCOMPARE(rec.name, sharedName);
      categories.insert(rec.category);
    }
    QVERIFY(categories.contains(PresetService::PrinterCat));
    QVERIFY(categories.contains(PresetService::PrintCat));
  }

  void activePrinterFlushDatasetWinsOverFirstPrinter()
  {
    // A full vendor catalogue exceeds the 16-colour matrix limit.
    VendorProfiles profiles;
    QVERIFY(profiles.prepare());
    QTemporaryDir library;
    QVERIFY(library.isValid());
    constexpr auto printer = PresetService::PrinterCat;
    constexpr auto filament = PresetService::FilamentCat;
    PresetService service(nullptr, factory);
    service.setUserPresetDir(library.path());
    QVERIFY(service.createCustomPreset(
        filament, QStringLiteral("FlushBlack"),
        {{QStringLiteral("default_filament_colour"), QStringLiteral("#000000")}}));
    QVERIFY(service.createCustomPreset(
        filament, QStringLiteral("FlushWhite"),
        {{QStringLiteral("default_filament_colour"), QStringLiteral("#FFFFFF")}}));
    QVERIFY(service.createCustomPreset(
        printer, QStringLiteral("PrinterDataset1"),
        {{QStringLiteral("nozzle_flush_dataset"), 1}}));
    QVERIFY(service.createCustomPreset(
        printer, QStringLiteral("PrinterDataset0"),
        {{QStringLiteral("nozzle_flush_dataset"), 0}}));

    auto expectedMatrix = [&](int dataset) {
      const QStringList colours = service.activeFilamentColours();
      const OWzx::FlushVolCalculator calc(0, OWzx::g_max_flush_volume, dataset);
      auto parseHex = [](const QString &hex) -> std::tuple<int, int, int> {
        QString h = hex.trimmed();
        if (h.startsWith(QLatin1Char('#')))
          h = h.mid(1);
        bool ok = false;
        const unsigned int val = h.toUInt(&ok, 16);
        if (!ok || h.length() < 6)
          return {255, 255, 255};
        return {int((val >> 16) & 0xFF), int((val >> 8) & 0xFF), int(val & 0xFF)};
      };
      QVariantList out;
      for (int i = 0; i < colours.size(); ++i) {
        const auto [sr, sg, sb] = parseHex(colours[i]);
        for (int j = 0; j < colours.size(); ++j) {
          if (i == j) {
            out.append(0);
            continue;
          }
          const auto [dr, dg, db] = parseHex(colours[j]);
          out.append(calc.calcFlushVol(255, sr, sg, sb, 255, dr, dg, db));
        }
      }
      return out;
    };

    QVERIFY(service.setSelectedPresetForCategory(printer, QStringLiteral("PrinterDataset1")));
    const QVariantList mat1 = service.calculateFlushMatrix();
    QVERIFY(!mat1.isEmpty());
    QCOMPARE(mat1, expectedMatrix(1));

    QVERIFY(service.setSelectedPresetForCategory(printer, QStringLiteral("PrinterDataset0")));
    const QVariantList mat0 = service.calculateFlushMatrix();
    QCOMPARE(mat0, expectedMatrix(0));
    QVERIFY(mat0 != mat1);
  }

private:
  QTemporaryDir settings;
};

QTEST_GUILESS_MAIN(PresetWriteConflictTests)
#include "PresetWriteConflictTests.moc"
