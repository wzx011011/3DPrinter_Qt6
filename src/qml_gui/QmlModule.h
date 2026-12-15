#pragma once

#include <QQmlEngine>

// Force the generated registration unit into consumers of the static NO_PLUGIN library.
extern void qml_register_types_OWzx();

namespace OWzx
{
inline void registerQmlModule(QQmlEngine &engine)
{
  qml_register_types_OWzx();
  // The module is embedded under RESOURCE_PREFIX /qml, outside Qt's
  // default qrc:/qt/qml root. Resolve its qmldir without a build tree.
  engine.addImportPath(QStringLiteral("qrc:/qml"));
}
}
