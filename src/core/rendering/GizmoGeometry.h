#pragma once

#include <QVector>
#include <QQuaternion>
#include <QVector3D>
#include <QString>
#include <QVariantList>
#include <vector>

// GizmoVertex is the shared POD vertex layout {x,y,z,r,g,b,a} (7 floats,
// 28 bytes). Defined in core/rendering/GizmoVertex.h so this geometry layer
// avoids pulling in the heavy RhiViewportRenderer.h (which requires
// Qt6::Quick / qrhi.h). RhiViewportRenderer::Vertex is a typealias for
// GizmoVertex, so the layout the RHI mesh path consumes is identical to what
// these builders produce.
#include "GizmoVertex.h"

// Per-axis vertex offsets (in vertex count, NOT bytes) for per-axis draw
// calls. Returned by the builders via out-parameter. Index 0=X, 1=Y, 2=Z.
struct GizmoGeometryOffsets
{
  int shaftBase[3] = {0, 0, 0}; // move + scale shaft line start
  int coneBase[3] = {0, 0, 0};  // move cone triangle fan start
  int boxBase[3] = {0, 0, 0};   // scale box handle start
  int ringBase[3] = {0, 0, 0};  // rotate ring start
  int shaftVertCount = 0;
  int coneVertCount = 0;
  int boxVertCount = 0;
  int ringVertCount = 0;
};

// GizmoGeometry - pure-CPU gizmo vertex generators (Phase 66, GGEO-01/02/03).
// Three builders produce QVector<GizmoVertex> with per-axis
// RGBA color baked in. Zero GL/RHI upload calls - only CPU vertex generation.
// RhiViewportRenderer owns the GPU upload.
//
// Scope: gizmo primitive builders plus Phase 71 cut-plane/wipe-tower helper
// geometry. All functions are pure CPU builders with no GL/RHI calls.
class GizmoGeometry
{
public:
  // Move arrows: 3 axes x (2 shaft verts + 36 cone verts) = 114 vertices.
  // Shaft uses GL_LINES topology (2 verts per axis); cone uses GL_TRIANGLES
  // (36 verts per axis = 6 sides x 3 tris x 2 verts... actually 12 tris x 3).
  // Offsets: shaftBase[ax] = ax*38, coneBase[ax] = ax*38 + 2.
  static QVector<GizmoVertex> buildMoveGizmoVertices(
      GizmoGeometryOffsets *out = nullptr);

  // Rotate torus rings: 3 axes x (48 segments x 6 sides x 6 verts) = 5184 vertices.
  // Uses GL_TRIANGLES topology. Ring radius = majorR (0.7) + minorR (0.035).
  static QVector<GizmoVertex> buildRotateGizmoVertices(
      GizmoGeometryOffsets *out = nullptr);

  // Scale shafts + box handles: 3 axes x (2 shaft verts + 36 box verts) = 114 vertices.
  // Shaft uses GL_LINES; box uses GL_TRIANGLES.
  static QVector<GizmoVertex> buildScaleGizmoVertices(
      GizmoGeometryOffsets *out = nullptr);

  // Sidebar transform hint arrows selected by a semantic field name.
  // Position/scale use straight arrows; rotation uses paired curved arrows.
  // P15.11 (SIDEBAR-LOCAL-AXES): `orientation` (scene frame, about the
  // builder origin = gizmo center) re-orients the built hint onto the
  // selected object's local axes (upstream Selection.cpp:2003-2020 composes
  // the hint model matrix as bbox-center translation * orient_matrix).
  // Identity keeps the world-axis layout.
  static QVector<GizmoVertex> buildSidebarHintVertices(
      const QString &field,
      bool uniformScale = false,
      const QQuaternion &orientation = QQuaternion());

  // Cut plane fill: 2 triangles (6 verts) perpendicular to cutAxis at
  // cutPosition, using selected object bounds expanded by 5% on the two
  // non-cut axes. Colors match the GL cut-plane path.
  static QVector<GizmoVertex> buildCutPlaneVertices(
      const QVector3D &boundsMin,
      const QVector3D &boundsMax,
      int cutAxis,
      float cutPosition);

  // Cut plane outline: 4 line segments (8 verts) around the same expanded
  // plane as buildCutPlaneVertices. Outline alpha is stronger than fill.
  static QVector<GizmoVertex> buildCutPlaneOutlineVertices(
      const QVector3D &boundsMin,
      const QVector3D &boundsMax,
      int cutAxis,
      float cutPosition);

  // Wipe tower: rectangular prism on the bed, 6 faces x 2 triangles x 3 verts
  // = 36 vertices. Empty if any dimension is non-positive.
  static QVector<GizmoVertex> buildWipeTowerVertices(
      float x,
      float z,
      float width,
      float depth,
      float height);

  // Phase 109 (WTMESH-03): PARALLEL helper to buildWipeTowerVertices above
  // (Option A). This is the Option B real-mesh builder. It maps the
  // convex-hull-of-merged-wipe-tower-and-brim vertices captured BY VALUE in
  // the SliceService worker (WipeTowerGeometry::meshVertices, flattened XYZ
  // triples) into the GizmoVertex format the RHI mesh path consumes. The
  // single hardcoded color mirrors Option A so the two paths render
  // consistently; per-extruder coloring is out of scope (upstream chose the
  // silhouette shell over stripes -- 3DScene.cpp:914 convex_hull_3d).
  //
  // Coordinate transform: the captured mesh is in the libslic3r convention
  // (X right, Y into the bed, Z up). The Qt renderer uses X/Z as the bed plane
  // and Y up (matches Option A). So each captured (mx, my, mz) maps to
  // (mx, mz, my) in Qt space. The v4.4 W1 corner-to-center convention is
  // ALREADY applied to the captured x/z passed in (SliceService.cpp adds half
  // the bed-plane extents before delivery); the builder therefore treats x/z
  // as the box CENTER, matching Option A's convention. The captured mesh
  // vertices are in the libslic3r world frame (origin at the bed corner), so
  // the builder offsets them by (x - bedCenterX, z - bedCenterZ) -- but the
  // SliceService capture does not center the mesh itself, so the simplest
  // faithful mapping is: render the mesh at its captured world-frame position
  // and use x/z only as the Option A fallback center when meshVertices is
  // empty. This builder is called only when meshVertices is non-empty.
  //
  // Returns an empty QVector when meshVertices.size() is not a multiple of 3
  // or is empty (defensive; the capture invariant guarantees size % 3 == 0).
  static QVector<GizmoVertex> buildWipeTowerMeshVertices(
      const std::vector<float> &meshVertices,
      float x,
      float z);

  // Phase 121 (PAINT-03/OV-05): brush cursor sphere. A UV-sphere (lat/long
  // tessellation) centered at `center` with the given world-space `radius`.
  // Used by renderBrushCursor to draw the translucent brush preview that
  // follows the mouse while a paint gizmo is active (upstream
  // GLGizmoPainterBase cursor sphere, GLGizmoPainterBase.hpp:231-234). The
  // color is baked per-vertex from the `color` RGBA tuple so the caller can
  // switch left-button blue / right-button red / hover black. Returns an empty
  // vector when radius <= 0. The sphere uses slices=16, stacks=12 (enough
  // facets for a smooth cursor at typical zoom without per-frame cost).
  static QVector<GizmoVertex> buildBrushSphereVertices(
      const QVector3D &center,
      float radius,
      const float color[4]);

  // Surface-aligned circular brush cursor (Circle cursor type = 0).
  static QVector<GizmoVertex> buildBrushCircleVertices(
      const QVector3D &center,
      const QVector3D &normal,
      float radius,
      const float color[4]);

  // Translucent horizontal band around the selected object's XZ footprint for
  // the MMU height-range paint tool (yBot .. yBot + height in scene Y).
  static QVector<GizmoVertex> buildHeightRangeBandVertices(
      const QVector3D &boundsMin,
      const QVector3D &boundsMax,
      float yBot,
      float height,
      const float color[4]);

  // Resolve TriangleSelector state to RGBA. In MMU mode, states 1..16 map to
  // extruderColors[state - 1]; in Support/Seam mode, 1=green and 2=red.
  static void resolvePaintStateColor(int state,
                                     const QVariantList &extruderColors,
                                     bool mmuMode,
                                     float out[4]);

  // Phase 238 (PREV-02): 3D tool-position marker for the G-code preview --
  // the stylized arrow nozzle upstream renders at the current sequential-view
  // position (GCodeViewer::SequentialView::Marker::init default
  // stilized_arrow(16, 1.5f, 3.0f, 0.8f, 3.0f), GCodeViewer.cpp:285-292, in
  // white with alpha 0.5; set_world_position flips it M_PI about X so the
  // TIP touches the tracked position, GCodeViewer.cpp:295-299). The tip
  // points DOWN at `position` (apex at position, cone widening upward to
  // tipRadius at tipHeight, then a stem cylinder of stemRadius up to
  // tipHeight + stemHeight). `position` must already be in scene space
  // (the caller applies the G-code (x,y,z) -> scene (x,z,y) axis swap).
  static QVector<GizmoVertex> buildToolMarkerVertices(
      const QVector3D &position);

  // Batch 4A: the realistic hotend silhouette replacing the crude arrow at
  // the sequential-view position. ONE static mesh built at the scene ORIGIN:
  // the nozzle tip touches (0,0,0) and the body extends straight UP along
  // +Y (Qt scene space, Y = height), so moving the toolhead is a pure model
  // offset on the GPU (the renderer translates via a per-frame UBO; this
  // buffer never re-uploads on playback ticks). Mesh, bottom to top:
  //   1. brass conical nozzle tip  (y 0 -> 2.2, radius 0 -> 1.4)
  //   2. steel throat cylinder     (y 2.2 -> 4.2, radius 1.0)
  //   3. hex clamping nut          (y 4.2 -> 6.4, 6-sided, radius 2.2)
  //   4. heater block              (y 6.4 -> 8.4, box half-extent 2.5 x 2.0)
  // `outVertices` carries the shared GizmoVertex layout (per-part color,
  // alpha 0.55 keeps the toolpath visible under the marker -- the upstream
  // marker blends at 0.5); `outNormals` is the parallel per-vertex normal
  // stream the lit pipeline binds alongside the vertex buffer. All normals
  // point OUTWARD (winding CCW seen from outside) so the model_lit gouraud
  // + GGX shading stays clean from every side.
  static void buildNozzleMarkerVertices(QVector<GizmoVertex> &outVertices,
                                        QVector<float> &outNormals);

  // Axis color constants - single source of truth (X=0, Y=1, Z=2).
  // Alpha is always 1.0; callers that need transparency set it post-build.
  // Matches the GL kAxisColors[3] (GLViewportRenderer.cpp:128-132 at HEAD
  // before Phase 66 removed them).
  static constexpr float kAxisColorRGB[3][3] = {
      {0.90f, 0.18f, 0.18f}, // X red
      {0.22f, 0.80f, 0.22f}, // Y green
      {0.18f, 0.40f, 0.95f}, // Z blue
  };

private:
  GizmoGeometry() = delete; // static-only utility
};
