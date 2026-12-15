#pragma once

#include <QString>
#include <QStringView>

namespace Slic3r {
class Model;
}

namespace OWzx {

enum class MeshExportResult { Written, Empty, WriteFailed };

// The caller owns a stable model for the duration of the write. A worker
// passes its snapshot here and never accesses the live project.
MeshExportResult exportModelMesh(const Slic3r::Model &model, const QString &path,
                                 QStringView format);

} // namespace OWzx
