#pragma once

#include <QByteArray>
#include <QPromise>
#include <QString>
#include <QStringList>
#include <QUrl>

namespace OWzx::LocalAi {

struct Model {
  QString tag;
  QByteArray manifest;
  QString name() const;
  QString digest() const;
  qint64 bytes() const;
  bool valid() const { return !tag.isEmpty(); }
};

const QList<Model> &catalog();
Model find(const QString &name);
QString defaultRoot();
QString modelPath(const QString &root, const Model &model);
bool installed(const QString &root, const Model &model);
QString executable(const QString &root);
QString managedPython(const QString &root);

// All disk hashing, transfers and environment preparation run on a worker.
// The future yields one error string (empty on success), or is cancelled.
struct Paths {
  QString root;
  QUrl registry = QUrl(QStringLiteral("https://registry.ollama.ai"));
  QString ollama;
};
using Job = QPromise<QString>;
void install(Job &job, const Paths &paths, const Model &model);
QString managedNode(const QString &root);
void installThree(Job &job, const QString &root);
void installReconstruction(Job &job, const QString &root, const QString &scripts);
void installCad(Job &job, const QString &root);
void remove(Job &job, const QString &root, const Model &model);

} // namespace OWzx::LocalAi
