#pragma once

// CadQuadViewRenderer — deterministic offscreen 4-view (isometric / front /
// top / right) shaded CAD mesh renderer for multimodal VLM self-inspection
// and QML parametric preview cards.
//
// Design constraints:
//   - Lives in src/core/services; zero dependencies on src/qml_gui or GPU/RHI.
//   - Works identically in offscreen tests, headless CLI, and live GUI without
//     blocking or stalling the Metal/QtQuick render thread.

#include "core/services/CadParametricService.h"

#include <QImage>
#include <QVector>
#include <QVector3D>
#include <libslic3r/TriangleMesh.hpp>
#include "core/services/VibeSurface.h"

namespace OWzx {
struct OrbitScene {
  indexed_triangle_set scene;
  size_t firstPart = 0;
  QVector3D bboxMin;
  QVector3D bboxMax;
};

QString encodePngDataUrl(const QImage &image);
QImage renderOrbitImage(const OrbitScene &scene, double yaw, double pitch, SurfaceView &map);
QString renderOrbitView(const indexed_triangle_set &scene, size_t firstPart, double yaw, double pitch,
                        SurfaceView &map);
QStringList renderPartViews(const indexed_triangle_set &scene, const Slic3r::BoundingBoxf3 &box,
                            size_t firstPart, QVector<SurfaceView> *maps = nullptr,
                            QVector<QImage> *images = nullptr);

/// Renders 4 shaded orthographic/isometric PNG views from an STL file on disk.
CadQuadViewSnapshot renderStlQuadViews(const QString &stlPath,
                                       int objectIndex = -1,
                                       quint64 stableId = 0,
                                       int imageSizePx = 384);

/// Renders 4 high-clarity true-color multi-angle inspection views covering all
/// 6 sides (Front-3/4 Iso, Rear-3/4 Iso, Front+Rear split, Right+Top split)
/// when `colorParts` is non-empty, or falls back to single-color 6-angle
/// inspection views from `fallbackStlPath`. Keeps `views.size() == 4` for
/// seamless compatibility with the 2x2 QML preview grid and 8-image CLI cap.
CadQuadViewSnapshot renderColoredCadViews(const QList<CadColorPart> &colorParts,
                                          const QString &fallbackStlPath,
                                          int objectIndex = -1,
                                          quint64 stableId = 0,
                                          int imageSizePx = 512);

/// ICadOffscreenViewProvider implementation backed by CadParametricService's
/// generated watertight STL artifact + deterministic CPU z-buffer shading.
class CadMeshQuadViewProvider final : public ICadOffscreenViewProvider {
 public:
  explicit CadMeshQuadViewProvider(CadParametricService *cad) : cad_(cad) {}

  CadQuadViewSnapshot captureObjectQuadViews(int objectIndex,
                                             int imageSizePx = 384) override;

 private:
  CadParametricService *cad_ = nullptr;
};

}  // namespace OWzx
