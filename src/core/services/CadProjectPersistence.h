#pragma once

// CadProjectPersistence — JSON codec + .3mf persistence for parametric CAD
// records (Metadata/owzx_parametric_cad.json, embedded by
// Project3mfSidecars via CadParametricService).
//
// Owns every byte-level JSON representation of the Cad* data structs:
//   - The toJson()/toVariantMap()/toMetadataJson()/image-block codecs
//     declared on CadParamDescriptor / CadGeometryCheck / CadBuildStep /
//     CadBuildResult / CadParametricRecord / CadRenderedView /
//     CadQuadViewSnapshot (defined here, declared in CadParametricService.h).
//   - serializeRecordsJson(): the compact "version 1" record list stored in
//     .3mf projects.
//   - parseRecordsJson(): backward-compatible reader for the same file.
//     Legacy single-engine records without an "engine" field deserialize as
//     "build123d"; scratch paths and timeline artifacts are session-only;
//     missing "initialParams" fall back to "params"; any unknown
//     extra fields are ignored.
//
// Design constraints (see .codex/rules/core-architecture.md):
//   - Lives in src/core/services; zero dependencies on src/qml_gui.

#include <QByteArray>
#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QString>
#include <QVector3D>

#include <functional>
#include <optional>

#include "core/services/CadParametricService.h"

namespace OWzx {

namespace CadProjectPersistence {

// ── Shared JSON ↔ geometry vector codecs ────────────────────────────────────

QJsonObject vec3ToJson(const QVector3D &v);
QJsonArray vec3ToArray(const QVector3D &v);
CadParamDescriptor parseParamDescriptor(const QJsonObject &obj);
CadGeometryCheck parseGeometryCheck(const QJsonObject &obj);

// ── .3mf Metadata/owzx_parametric_cad.json record file ─────────────────────

/// Resolves the object index written per record. Return std::nullopt to skip
/// the record entirely (used to drop records whose model object was deleted
/// when saving the project).
using RecordIndexResolver =
    std::function<std::optional<int>(const CadParametricRecord &)>;

/// Serializes records (in caller order) to the compact "version 1" JSON
/// document embedded in .3mf projects. Empty output when no record survives.
QByteArray serializeRecordsJson(const QList<CadParametricRecord> &records,
                                const RecordIndexResolver &resolveObjectIndex);

/// Parses a serialized record file. Returns false when `jsonBytes` is empty
/// or unparsable; otherwise appends one record per valid entry to
/// `recordsOut` (project-specific object matching is the caller's job).
/// Invalid entries (empty "cadId" or "script") are skipped.
bool parseRecordsJson(const QByteArray &jsonBytes,
                      QList<CadParametricRecord> *recordsOut);

}  // namespace CadProjectPersistence

}  // namespace OWzx
