#include "RhiViewport.h"

#include "core/model/PartPlateList.h"
#include "core/rendering/GizmoCenter.h"
#include "core/rendering/GizmoMath.h"
#include "core/rendering/NavigatorCube.h"
#include "core/rendering/ObjectPicking.h"
#include "core/rendering/PickingRaycaster.h"
#include "core/services/PreviewRenderPackage.h"

#include <cstring>
#include <QBuffer>
#include <QByteArray>
#include <QColor>
#include <QCursor>
#include <QHoverEvent>
#include <QImage>
#include <QMatrix4x4>
#include <QMouseEvent>
#include <QPainter>
#include <QSvgRenderer>
#include <QTimer>
#include <QVector4D>
#include <QWheelEvent>
#include <QtGlobal>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

void RhiViewport::setNavigatorEnabled(bool enabled)
{
  if (m_navigatorEnabled == enabled)
    return;
  m_navigatorEnabled = enabled;
  if (!enabled) {
    m_navigatorHoverBox = -1;
    m_navigatorHoverFaceNormal = {};
    if (m_navigatorSnapTimer)
      m_navigatorSnapTimer->stop();
    m_navigatorSnapFramesLeft = 0;
    m_navigatorPressActive = false;
    m_navigatorDragging = false;
  }
  emit navigatorEnabledChanged();
  emit navigatorLabelsChanged();
  update();
}

NavigatorCube::RectF RhiViewport::navigatorRect() const
{
  const float size = NavigatorCube::kRectSizePx;
  return NavigatorCube::RectF{0.0f, float(height()) - size - float(m_navigatorBottomOffset),
                              size, size};
}

// OWZX-PERF (2026-11-09): the navigator label list was rebuilt on every
// property read — six Repeater delegates each call navigatorLabels() per
// frame mid-orbit, so the C++ projection ran 6x per frame and each call
// allocated a fresh QVariantList across the QML boundary. Memoize on a stamp
// of everything the projection depends on (view matrix, item size, offset,
// enabled flag); the six per-frame reads now share one build.
namespace {
quint64 navigatorLabelStamp(const RhiViewport &v, const QMatrix4x4 &view,
                            const NavigatorCube::RectF &rect, bool enabled)
{
  quint64 h = 1469598103934665603ull;
  auto mix = [&h](quint64 k) {
    h ^= k;
    h *= 1099511628211ull;
  };
  const float *m = view.constData();
  for (int i = 0; i < 16; ++i) {
    quint32 bits;
    static_assert(sizeof(bits) == sizeof(*m));
    std::memcpy(&bits, m + i, sizeof(bits));
    mix(bits);
  }
  mix(quint64(qHash(rect.x)) ^ (quint64(qHash(rect.y)) << 1));
  mix(quint64(qHash(rect.w)) ^ (quint64(qHash(rect.h)) << 1));
  mix(quint64(qHash(v.height())) ^ (quint64(enabled) << 32));
  return h;
}
} // namespace

QVariantList RhiViewport::navigatorLabels() const
{
  const NavigatorCube::RectF rect = navigatorRect();
  const quint64 stamp =
      navigatorLabelStamp(*this, m_camera.viewMatrix(), rect, m_navigatorEnabled);
  if (m_navLabelsStamp == stamp)
    return m_navLabelsCache;
  QVariantList labels = buildNavigatorLabels(rect);
  m_navLabelsCache = std::move(labels);
  m_navLabelsStamp = stamp;
  return m_navLabelsCache;
}

QString RhiViewport::navigatorFaceName(const QVector3D &normal)
{
  // ImGuizmo face labels (ImGuizmo.cpp:5686-5691 upstream in
  // GLCanvas3D::_render_3d_navigator): Front/Back/Top/Bottom/Left/Right in the
  // cube frame (X right, Y up, Z front). Returned untranslated so QML owns
  // qsTr().
  if (normal.y() > 0.5f) return QStringLiteral("top");
  if (normal.y() < -0.5f) return QStringLiteral("bottom");
  if (normal.x() > 0.5f) return QStringLiteral("right");
  if (normal.x() < -0.5f) return QStringLiteral("left");
  if (normal.z() > 0.5f) return QStringLiteral("front");
  if (normal.z() < -0.5f) return QStringLiteral("back");
  return QString();
}

QVariantList RhiViewport::buildNavigatorLabels(const NavigatorCube::RectF &rect) const
{
  QVariantList labels;
  if (!m_navigatorEnabled)
    return labels;
  const NavigatorCube::CameraBasis basis =
      NavigatorCube::cameraBasis(m_camera.viewMatrix());
  // Front-bottom-left slic3r origin (-0.5, -0.5, +0.5), matching OverlayPass
  // axis arrows so X (red), Y (green, scene -Z), Z (blue, scene +Y) sit right
  // at their respective arrow tips and never collide with visible face labels.
  const QVector3D origin(-0.5f, -0.5f, 0.5f);
  const struct
  {
    const char *text;
    const char *colorHex;
    QVector3D axis;
    QVector3D faceA;
    QVector3D faceB;
  } axes[3] = {
      {"X", "#E04F54", QVector3D(1, 0, 0), QVector3D(0, -1, 0), QVector3D(0, 0, 1)},
      {"Y", "#2EB86E", QVector3D(0, 0, -1), QVector3D(-1, 0, 0), QVector3D(0, -1, 0)},
      {"Z", "#3D85EB", QVector3D(0, 1, 0), QVector3D(-1, 0, 0), QVector3D(0, 0, 1)},
  };
  for (const auto &axis : axes) {
    const bool axisVisible = QVector3D::dotProduct(axis.faceA, basis.forward) < 0.0f
        || QVector3D::dotProduct(axis.faceB, basis.forward) < 0.0f;
    if (!axisVisible)
      continue;
    const QPointF p = NavigatorCube::projectToRect(origin + axis.axis * 1.24f,
                                                   basis, rect);
    labels.append(QVariantMap{
        {"kind", QStringLiteral("axis")},
        {"text", QString::fromLatin1(axis.text)},
        {"color", QString::fromLatin1(axis.colorHex)},
        {"opacity", 0.95},
        {"x", p.x()},
        {"y", p.y()}});
  }
  const QVector3D normals[6] = {
      QVector3D(1, 0, 0), QVector3D(-1, 0, 0), QVector3D(0, 1, 0),
      QVector3D(0, -1, 0), QVector3D(0, 0, 1), QVector3D(0, 0, -1)};
  for (const QVector3D &n : normals) {
    const float facing = -QVector3D::dotProduct(n, basis.forward);
    if (facing <= 0.16f)
      continue;
    const QString face = navigatorFaceName(n);
    if (face.isEmpty())
      continue;
    const double opacity = qBound(0.0, double((facing - 0.16f) / 0.24f), 1.0);
    const QPointF p = NavigatorCube::projectToRect(n * 0.5f, basis, rect);
    labels.append(QVariantMap{
        {"kind", QStringLiteral("face")},
        {"text", face},
        {"opacity", opacity},
        {"x", p.x()},
        {"y", p.y()}});
  }
  return labels;
}

// ── PLATEICONS-GL: bed icon atlas + picking (upstream render_icons) ─────────
namespace {
constexpr int kIconAtlasSize = 2048;
constexpr int kIconCell = 128;
// World-space heights (mm at the 200mm reference bed, PartPlate.cpp:61-70):
// icon cells render 16 units tall, the pencil 9, the name text ~10
// (PARTPLATE_PLATENAME_OFFSET_Y).
constexpr float kNameWorldHeight = 11.0f;
// Name text inset from the plate's far-left corner (gap-left, PartPlate.cpp:64).
constexpr float kNameTextInset = 3.0f;
// Pixel size of the name/badge font rasterized into the atlas; the name
// UV window and the name-width metrics both derive from it.
constexpr int kNameFontPixelSize = 72;
// AXES-ROT note: PrepareSceneData::setBed normalizes the QML bed origin into
// the scene frame (m_bedOriginY ends up as the plate's far/min-Z edge,
// PrepareSceneData.cpp:160-169/1250); every plateIconRect call below feeds
// -(m_bedOriginY + m_bedDepth) so the icon math shares that frame.

// ── Q2: atlas row layout ────────────────────────────────────────────────────
// Rows 0-1: the 6 column icon slots (rest/hover). Row 2: two-state extras
// (unlocked lock, changed settings, pencil). Rows kBadgeRow0..: index
// badges, kAtlasCellsPerRow per row. Rows kNameRow0..: plate names, one
// kNameCellSpan-wide block each. The badge cells used to sit in the single
// row 3 with the plate index as the column (IconCellRef{p, 3}) -- the atlas
// is only 2048/128 = 16 cells wide while kMaxPlateCount = 36
// (PartPlateList.h:32), so plate 17+ sampled outside the atlas. Badges now
// flow onto extra rows, and the row budget is a compile-time contract
// between the atlas geometry and kMaxPlateCount.
//
// S6: the atlas holds ONE theme variant set at a time (15 of 16 rows: 2
// column + 1 extras + 3 badge + 9 name; upstream picks plate_X.svg vs
// plate_X_dark.svg by color mode, PartPlate.cpp:4371-4380). The audit's
// "rasterize both variants" sketch does NOT fit: 4 column + 2 extras + 3
// badge + 9 name = 18 rows > 16, so a ThemeState flip re-rasters the whole
// atlas into the same cells instead (one 2048² raster + one re-upload per
// user-initiated flip; the static_assert below locks this row budget).
constexpr int kAtlasCellsPerRow = kIconAtlasSize / kIconCell;
constexpr int kBadgeRow0 = 3;
constexpr int kBadgeRowCount =
    (OWzx::kMaxPlateCount + kAtlasCellsPerRow - 1) / kAtlasCellsPerRow;
constexpr int kNameCellSpan = 4;  // 512px block per plate name
constexpr int kNamesPerRow = kAtlasCellsPerRow / kNameCellSpan;
constexpr int kNameRow0 = kBadgeRow0 + kBadgeRowCount;
constexpr int kNameRowCount =
    (OWzx::kMaxPlateCount + kNamesPerRow - 1) / kNamesPerRow;
// Text inset (px) applied identically when rasterizing a name block and
// when mapping its UV window, so the quad samples exactly the drawn text.
constexpr int kNameCellTextInset = 8;
static_assert(kIconAtlasSize % kIconCell == 0,
              "atlas cells must tile the atlas exactly");
static_assert(kNamesPerRow * kNameCellSpan == kAtlasCellsPerRow,
              "name blocks must tile an atlas row exactly");
static_assert(kNameRow0 + kNameRowCount <= kAtlasCellsPerRow,
              "plate icon atlas row budget overflows for kMaxPlateCount plates "
              "(grow the atlas or shrink the name cells)");

struct IconCellRef
{
  int col = 0;
  int row = 0;
};

// Badge cell of plate `p` (multi-row flow; see the layout block above).
IconCellRef badgeCellRef(int plateIndex)
{
  return IconCellRef{plateIndex % kAtlasCellsPerRow,
                     kBadgeRow0 + plateIndex / kAtlasCellsPerRow};
}

// Name block (row, column) of plate `p` -- the raster painter and the quad
// UV window both resolve through these so the two can never drift.
int nameCellRow(int plateIndex) { return kNameRow0 + plateIndex / kNamesPerRow; }
int nameCellCol(int plateIndex)
{
  return (plateIndex % kNamesPerRow) * kNameCellSpan;
}

// Q2: single source for the plate-name width formula. refreshPlateIconQuads
// (quad build + pencil rect) and plateIconAt (pencil hit test) used to
// duplicate it; a drift would have made the hover rect disagree with the
// rendered pencil. `textPixels` is the raster-font advance, `aspect` its
// ratio to the font size (texture space), `worldWidth` the clamped world
// width actually used on the bed.
struct PlateNameMetrics
{
  int textPixels = 0;
  float aspect = 0.0f;
  float worldWidth = 0.0f;
};

// Display name shared by the atlas raster and the width metrics (upstream
// falls back to "Untitled" for unnamed plates).
QString plateDisplayName(const QVariantMap &plateState)
{
  const QString name = plateState.value(QStringLiteral("name")).toString();
  return name.isEmpty() ? QStringLiteral("Untitled") : name;
}

// The vertical window sampled by the name quad, in atlas pixels: the FULL
// font line height (ascent + descent). The quad used to sample exactly
// kNameFontPixelSize rows, but the raster font's ascent alone exceeds that,
// so every glyph's baseline landed below the window and the letters shaved
// a few pixels off their bottoms (the "text still slightly cut" report).
int nameWindowPx()
{
  QFont font;
  font.setPixelSize(kNameFontPixelSize);
  return QFontMetrics(font).height();
}

PlateNameMetrics plateNameMetrics(const QVariantMap &plateState, float bedWidth)
{
  const QString displayName = plateDisplayName(plateState);
  QFont font;
  font.setPixelSize(kNameFontPixelSize);
  const QFontMetrics fm(font);
  const int textPixels = fm.horizontalAdvance(displayName);
  // Aspect uses the same full-line window the quad samples (see
  // nameWindowPx) so the world width tracks the rasterized ink box.
  const float aspect = float(textPixels) / float(nameWindowPx());
  return PlateNameMetrics{textPixels, aspect,
                          qMin(aspect * kNameWorldHeight, bedWidth * 0.35f)};
}

// S6: takes the full icon stem; buildPlateIconAtlas appends the theme
// variant suffix ("_dark" / "") per ThemeState, mirroring upstream
// PartPlate.cpp:4371-4380 (m_is_dark ? "plate_X_dark.svg" : "plate_X.svg").
QString iconSvgPath(const QString &base)
{
  return QStringLiteral(":/qml/assets/icons/%1.svg").arg(base);
}

void rasterSvgCell(QImage &atlas, int col, int row, const QString &path)
{
  QSvgRenderer svg(path);
  const QRect cell(col * kIconCell, row * kIconCell, kIconCell, kIconCell);
  if (!svg.isValid()) {
    qWarning("[PLATEICONS] missing icon asset: %s", qPrintable(path));
    return;
  }
  // 10px inset so the rounded frame breathes inside the cell AND deep mip
  // levels stop bleeding the neighbor tile (mip 3 scales 128px cells to
  // 16px, where the old 6px inset thinned to under a pixel).
  const QRect target = cell.adjusted(10, 10, -10, -10);
  QPainter painter(&atlas);
  svg.render(&painter, target);
  painter.end();
}
  // Shared bed-model overhang anchors for a single plate so refreshPlateIconQuads
  // and plateIconAt always agree on the rendered icon and pencil rectangles.
  struct PlateModelAnchors
  {
    float minX = 0.0f;
    float farZ = 0.0f;
    float rightAnchor = 0.0f;
    float farAnchor = 0.0f;
    bool hasModel = false;
  };

  PlateModelAnchors computePlateModelAnchors(int plateIndex, int plateCount,
                                             float bedWidth, float bedDepth,
                                             float bedOriginX, float bedOriginY,
                                             const RhiViewport::BedModelBounds &model)
  {
    PlateModelAnchors out;
    float plateOffX = 0.0f;
    float plateOffY = 0.0f;
    PrepareSceneData::plateGridOffset(plateIndex, plateCount, bedWidth, bedDepth,
                                      plateOffX, plateOffY);
    out.minX = bedOriginX + plateOffX;
    out.farZ = -(bedOriginY + bedDepth) + plateOffY;
    out.hasModel = model.valid;
    if (model.valid) {
      out.rightAnchor = out.minX + bedWidth * 0.5f + model.halfX + 2.0f;
      out.farAnchor = out.farZ + bedDepth * 0.5f - model.halfZ - 2.0f;
    }
    return out;
  }

  PrepareSceneData::PlateIconRect adjustedPlateIconRect(
      int plateIndex, int plateCount, int iconId,
      float bedWidth, float bedDepth, float bedOriginX, float bedOriginY,
      const PlateModelAnchors &anchors)
  {
    PrepareSceneData::PlateIconRect rect = PrepareSceneData::plateIconRect(
        plateIndex, plateCount, iconId, bedWidth, bedDepth,
        bedOriginX, -(bedOriginY + bedDepth));
    if (anchors.hasModel && anchors.rightAnchor > rect.x1) {
      const float shift = anchors.rightAnchor - rect.x1;
      rect.x0 += shift;
      rect.x1 += shift;
    }
    return rect;
  }

  PrepareSceneData::PlateIconRect adjustedPlateNameEditRect(
      int plateIndex, int plateCount, float nameWorldWidth,
      float bedWidth, float bedDepth, float bedOriginX, float bedOriginY,
      const PlateModelAnchors &anchors)
  {
    PrepareSceneData::PlateIconRect rect = PrepareSceneData::plateNameEditRect(
        plateIndex, plateCount, nameWorldWidth, bedWidth, bedDepth,
        bedOriginX, -(bedOriginY + bedDepth));
    if (anchors.hasModel && anchors.farAnchor < rect.z1) {
      const float shift = anchors.farAnchor - rect.z1;
      rect.z0 += shift;
      rect.z1 += shift;
    }
    return rect;
  }
}  // namespace

void RhiViewport::setPlateControlsVisible(bool visible)
{
  if (m_plateControlsVisible == visible)
    return;
  m_plateControlsVisible = visible;
  if (!visible) {
    m_hoverPlateIndex = -1;
    m_hoverPlateIconId = -1;
    if (!m_plateIconHover.isEmpty()) {
      m_plateIconHover.clear();
      unsetCursor();
      emit plateIconHoverChanged();
    }
  }
  refreshPlateIconQuads();
}

void RhiViewport::setPlateIconStates(const QVariantList &states)
{
  if (states == m_plateIconStates)
    return;
  m_plateIconStates = states;
  rebuildPlateIcons();
  emit plateIconStatesChanged();
}

void RhiViewport::rebuildPlateIcons()
{
  m_plateIconAtlasDirty = true;
  refreshPlateIconQuads();
  // refreshPlateIconQuads early-returns (before buildPlateIconAtlas) when
  // the canvas/plate context is not ready yet; building here as well keeps
  // the atlas non-null so the renderer's first sync pull never latches an
  // empty texture (that empty-first-pull left the column invisible until
  // an unrelated rebuild happened to fire again).
  buildPlateIconAtlas();
}

void RhiViewport::refreshPlateIconQuads()
{
  const int plateCount = m_plateCount;
  m_plateIconQuadBytes.clear();
  m_plateIconQuadCount = 0;
  // Q2: quad-only latch -- a hover swap re-uploads just this batch; the
  // atlas sync latch is set by buildPlateIconAtlas only when it re-rasters.
  m_plateIconQuadSyncDirty = true;
  if (!m_plateControlsVisible || m_canvasType != CanvasView3D || !m_showBed || plateCount <= 0) {
    update();
    return;
  }

  // Atlas cell per visual state (see the raster layout above refreshPlateIconQuads).
  const auto columnCell = [&](int slot, bool hovered) -> IconCellRef {
    return IconCellRef{slot, hovered ? 1 : 0};
  };
  const auto lockCell = [&](bool locked, bool hovered) -> IconCellRef {
    if (locked)
      return IconCellRef{3, hovered ? 1 : 0};   // row1 col3 hover / row0 col3
    return IconCellRef{hovered ? 1 : 0, 2};     // row2: unlocked / unlocked_hover
  };
  const auto settingsCell = [&](bool changed, bool hovered) -> IconCellRef {
    if (changed)
      return IconCellRef{hovered ? 3 : 2, 2};   // row2: changed / changed_hover
    return columnCell(4, hovered);              // plain settings slot
  };

  struct Vert
  {
    float x, y, z, u, v;
  };
  QVector<Vert> verts;
  const float f = PrepareSceneData::plateIconScale(m_bedDepth);
  const float uvStep = float(kIconCell) / float(kIconAtlasSize);
  // All overlay quads ride above the loaded bed model solid (drawn top =
  // raw top - 0.44 sit offset, matching uploadBedModelMesh), and the
  // far-edge/right bands anchor beyond the model's frame overhang — a fixed
  // 0.2mm lift + print-area anchor let vendor frames bury the name band
  // while the camera moved.
  const RhiViewport::BedModelBounds model = bedModelBounds();
  const float modelDrawnTop = model.valid ? model.topY - 0.44f : 0.0f;
  const float overlayLift = modelDrawnTop + 0.2f;

  const auto appendQuad = [&](const PrepareSceneData::PlateIconRect &rect,
                              const IconCellRef &cell) {
    const float u0 = float(cell.col) * uvStep;
    const float v0 = float(cell.row) * uvStep;
    const float u1 = u0 + uvStep;
    const float v1 = v0 + uvStep;
    const float lift = overlayLift;
    verts.append(Vert{rect.x0, lift, rect.z0, u0, v0});
    verts.append(Vert{rect.x1, lift, rect.z0, u1, v0});
    verts.append(Vert{rect.x1, lift, rect.z1, u1, v1});
    verts.append(Vert{rect.x0, lift, rect.z0, u0, v0});
    verts.append(Vert{rect.x1, lift, rect.z1, u1, v1});
    verts.append(Vert{rect.x0, lift, rect.z1, u0, v1});
  };

  for (int p = 0; p < plateCount; ++p) {
    const QVariantMap state = m_plateIconStates.value(p).toMap();
    const bool locked = state.value(QStringLiteral("locked")).toBool();
    const bool changed = state.value(QStringLiteral("custom")).toBool();

    // Per-plate model anchors: the renderer centers the solid on each plate,
    // so the drawn overhang is plateCenter +/- halfSize (plus a 2mm standoff).
    const PlateModelAnchors anchors = computePlateModelAnchors(
        p, plateCount, m_bedWidth, m_bedDepth, m_bedOriginX, m_bedOriginY, model);
    const float farZ = anchors.farZ;
    const float minX = anchors.minX;
    const float farAnchor = anchors.farAnchor;

    for (int icon = 0; icon <= int(PrepareSceneData::PlateIconId::MoveFront); ++icon) {
      IconCellRef cell;
      switch (icon) {
      case int(PrepareSceneData::PlateIconId::Lock):
        cell = lockCell(locked, p == m_hoverPlateIndex && m_hoverPlateIconId == icon);
        break;
      case int(PrepareSceneData::PlateIconId::Settings):
        cell = settingsCell(changed, p == m_hoverPlateIndex && m_hoverPlateIconId == icon);
        break;
      default:
        cell = columnCell(icon, p == m_hoverPlateIndex && m_hoverPlateIconId == icon);
        break;
      }
      const PrepareSceneData::PlateIconRect rect = adjustedPlateIconRect(
          p, plateCount, icon, m_bedWidth, m_bedDepth, m_bedOriginX, m_bedOriginY, anchors);
      appendQuad(rect, cell);
    }

    // Rename pencil (hoverable) sits right of the plate-name text, so the
    // name geometry is resolved first (PartPlate.cpp:646-663). The width
    // formula is single-sourced in plateNameMetrics (shared with the
    // plateIconAt pencil hit test).
    const PlateNameMetrics nameMetrics = plateNameMetrics(state, m_bedWidth);

    const bool pencilHover = p == m_hoverPlateIndex
                             && m_hoverPlateIconId == int(PrepareSceneData::PlateIconId::NameEdit);
    const PrepareSceneData::PlateIconRect pencilRect = adjustedPlateNameEditRect(
        p, plateCount, nameMetrics.worldWidth,
        m_bedWidth, m_bedDepth, m_bedOriginX, m_bedOriginY, anchors);
    appendQuad(pencilRect, IconCellRef{pencilHover ? 5 : 4, 2});

    // Plate-name text quad at the far-left corner; the uv window maps the
    // exact pixel bounds of the drawn text so the aspect holds. The text
    // hangs OUTSIDE the far edge (upstream grows the name quad outward from
    // bed_ext[3]), above the plate, in the gutter.
    {
      const float pxU = float(nameCellCol(p) * kIconCell + kNameCellTextInset);
      const float pxV = float(nameCellRow(p) * kIconCell + kNameCellTextInset);
      const float u0 = pxU / float(kIconAtlasSize);
      const float v0 = pxV / float(kIconAtlasSize);
      const float u1 = u0 + float(nameMetrics.textPixels) / float(kIconAtlasSize);
      // Full font line height — matches the rasterized band exactly so no
      // ink falls outside the sampled window (glyph bottoms were shaved).
      const float v1 = v0 + float(nameWindowPx()) / float(kIconAtlasSize);
      // Keep the on-screen glyph scale unchanged: the taller window maps to
      // a proportionally taller world band.
      const float worldH = kNameWorldHeight * float(nameWindowPx()) / float(kNameFontPixelSize);
      const float worldW = nameMetrics.aspect * worldH;
      const float lift = overlayLift;
      const float x0 = minX + kNameTextInset * f;
      float z1 = farZ - kNameTextInset * f;
      if (model.valid)
        z1 = qMin(z1, farAnchor);
      const float z0 = z1 - worldH;
      verts.append(Vert{x0, lift, z0, u0, v0});
      verts.append(Vert{x0 + worldW, lift, z0, u1, v0});
      verts.append(Vert{x0 + worldW, lift, z0 + worldH, u1, v1});
      verts.append(Vert{x0, lift, z0, u0, v0});
      verts.append(Vert{x0 + worldW, lift, z0 + worldH, u1, v1});
      verts.append(Vert{x0, lift, z0 + worldH, u0, v1});
    }

    // Index badge at the near-right corner (not pickable upstream). Badge
    // cells flow multi-row (Q2): kMaxPlateCount exceeds one 16-cell atlas
    // row, and badgeCellRef keeps the quad UV inside the rasterized cells.
    PrepareSceneData::PlateIconRect badgeRect =
        PrepareSceneData::plateIndexBadgeRect(p, plateCount, m_bedWidth,
                                              m_bedDepth, m_bedOriginX,
                                              -(m_bedOriginY + m_bedDepth));
    if (anchors.hasModel && anchors.rightAnchor > badgeRect.x1) {
      const float shift = anchors.rightAnchor - badgeRect.x1;
      badgeRect.x0 += shift;
      badgeRect.x1 += shift;
    }
    appendQuad(badgeRect, badgeCellRef(p));
  }

  m_plateIconQuadBytes.resize(verts.size() * int(sizeof(Vert)));
  if (!verts.isEmpty())
    std::memcpy(m_plateIconQuadBytes.data(), verts.constData(),
                m_plateIconQuadBytes.size());
  m_plateIconQuadCount = quint32(verts.size());
  buildPlateIconAtlas();
  update();
}

void RhiViewport::buildPlateIconAtlas()
{
  if (!m_plateIconAtlasDirty && !m_plateIconAtlas.isNull())
    return;
  m_plateIconAtlasDirty = false;
  // Q2: only a real re-raster latches the atlas sync pull -- a quad-only
  // hover refresh never re-stages the 2048x2048 image for synchronize().
  m_plateIconAtlasSyncDirty = true;
  m_plateIconAtlas = QImage(kIconAtlasSize, kIconAtlasSize,
                            QImage::Format_RGBA8888);
  m_plateIconAtlas.fill(Qt::transparent);

  // S6: one variant set per raster (see the atlas layout note above). The
  // cells are identical for both variants, so the quad UVs built in
  // refreshPlateIconQuads never depend on the theme.
  const bool dark = ThemeState::instance().isDark();
  const QString variant = dark ? QStringLiteral("_dark") : QString();

  // Row 0: column icons, rest state; row 1: the same slots hovered.
  static const char *columnIcons[6] = {
      "plate_close", "plate_orient", "plate_arrange",
      "plate_locked", "plate_settings", "plate_move_front"};
  for (int slot = 0; slot < 6; ++slot) {
    rasterSvgCell(m_plateIconAtlas, slot, 0,
                  iconSvgPath(columnIcons[slot] + variant));
    rasterSvgCell(m_plateIconAtlas, slot, 1,
                  iconSvgPath(QLatin1String(columnIcons[slot])
                              + QStringLiteral("_hover") + variant));
  }
  // Row 2: two-state extras (unlocked lock, changed settings, pencil).
  static const char *extraIcons[6] = {
      "plate_unlocked", "plate_unlocked_hover",
      "plate_settings_changed", "plate_settings_changed_hover",
      "plate_name_edit", "plate_name_edit_hover"};
  for (int slot = 0; slot < 6; ++slot)
    rasterSvgCell(m_plateIconAtlas, slot, 2, iconSvgPath(extraIcons[slot] + variant));

  // Label pen for the index badge + plate name text: upstream rasterizes
  // both with the theme-dependent gray of generate_plate_name_texture
  // (PartPlate.cpp:2141-2145 -- light {125,125,130} / dark {203,203,203},
  // upright); the former brand-green token (#18c75e) was the 2026-10-07
  // brand ruling superseded by the round2 pixel audit against the Orca
  // reference (R1B-16).
  const QColor labelColor(dark ? QColor(203, 203, 203) : QColor(125, 125, 130));

  for (int p = 0; p < m_plateCount; ++p) {
    const QVariantMap state = m_plateIconStates.value(p).toMap();
    const QString displayName = plateDisplayName(state);

    // Index badge "01" (multi-row flow -- see the atlas layout block for
    // why one cell per plate cannot stay in a single row).
    const IconCellRef badge = badgeCellRef(p);
    const QString idx = QStringLiteral("%1").arg(p + 1, 2, 10, QLatin1Char('0'));
    QPainter idxPainter(&m_plateIconAtlas);
    QFont idxFont;
    idxFont.setBold(true);
    idxFont.setPixelSize(kNameFontPixelSize);
    idxPainter.setFont(idxFont);
    idxPainter.setPen(labelColor);
    idxPainter.drawText(QRect(badge.col * kIconCell, badge.row * kIconCell,
                              kIconCell, kIconCell),
                        Qt::AlignCenter, idx);
    idxPainter.end();

    // Plate name (kNameCellSpan-wide block per plate, rows below the
    // badges; same cell helpers the quad UV window resolves through). The
    // band height equals the quad's sampled window (nameWindowPx = full
    // font line height) so no ink can fall outside the window: the raster
    // font's ascent alone exceeds kNameFontPixelSize, and the old 72px
    // window shaved every glyph's bottom.
    QPainter namePainter(&m_plateIconAtlas);
    QFont nameFont;
    nameFont.setPixelSize(kNameFontPixelSize);
    namePainter.setFont(nameFont);
    namePainter.setPen(labelColor);
    namePainter.drawText(QRect(nameCellCol(p) * kIconCell + kNameCellTextInset,
                               nameCellRow(p) * kIconCell + kNameCellTextInset,
                               kNameCellSpan * kIconCell - 2 * kNameCellTextInset,
                               nameWindowPx()),
                         Qt::AlignLeft | Qt::AlignVCenter, displayName);
    namePainter.end();
  }
}

bool RhiViewport::plateIconAt(const QPointF &position, int &plateIndex,
                              int &iconId) const
{
  plateIndex = -1;
  iconId = -1;
  if (!m_plateControlsVisible || m_canvasType != CanvasView3D || !m_showBed || m_plateCount <= 0)
    return false;
  const float aspect = height() > 0 ? float(width()) / float(height()) : 1.0f;
  QVector3D hit;
  if (!CameraController::groundPointOnPlane(cameraMvp(aspect),
                                            QSizeF(width(), height()),
                                            position, &hit))
    return false;
  const RhiViewport::BedModelBounds model = bedModelBounds();
  for (int p = 0; p < m_plateCount; ++p) {
    const PlateModelAnchors anchors = computePlateModelAnchors(
        p, m_plateCount, m_bedWidth, m_bedDepth, m_bedOriginX, m_bedOriginY, model);
    for (int icon = 0; icon <= int(PrepareSceneData::PlateIconId::NameEdit); ++icon) {
      if (icon == int(PrepareSceneData::PlateIconId::NameEdit)) {
        // The pencil rect depends on the rendered name width; resolve the
        // same single-source metrics and bed-model offset used when building
        // the quads.
        const QVariantMap state = m_plateIconStates.value(p).toMap();
        const PlateNameMetrics nameMetrics = plateNameMetrics(state, m_bedWidth);
        const PrepareSceneData::PlateIconRect pencil = adjustedPlateNameEditRect(
            p, m_plateCount, nameMetrics.worldWidth,
            m_bedWidth, m_bedDepth, m_bedOriginX, m_bedOriginY, anchors);
        if (hit.x() >= pencil.x0 && hit.x() <= pencil.x1
            && hit.z() >= pencil.z0 && hit.z() <= pencil.z1) {
          plateIndex = p;
          iconId = icon;
          return true;
        }
        continue;
      }
      const PrepareSceneData::PlateIconRect rect = adjustedPlateIconRect(
          p, m_plateCount, icon, m_bedWidth, m_bedDepth, m_bedOriginX, m_bedOriginY, anchors);
      if (hit.x() >= rect.x0 && hit.x() <= rect.x1
          && hit.z() >= rect.z0 && hit.z() <= rect.z1) {
        plateIndex = p;
        iconId = icon;
        return true;
      }
    }
  }
  return false;
}

// Plate icons take priority. Otherwise hit the actual printable footprint.
bool RhiViewport::plateBodyAt(const QPointF &position, int &plateIndex) const
{
  plateIndex = -1;
  if (!m_plateControlsVisible || m_canvasType != CanvasView3D || !m_showBed || m_plateCount <= 0)
    return false;
  const float aspect = height() > 0 ? float(width()) / float(height()) : 1.0f;
  QVector3D hit;
  if (!CameraController::groundPointOnPlane(cameraMvp(aspect),
                                            QSizeF(width(), height()),
                                            position, &hit))
    return false;
  for (int p = 0; p < m_plateCount; ++p) {
    const auto center = plateCenter(p);
    const float dx = hit.x() - center.x();
    const float dz = hit.z() - center.z();
    if (m_bedShapeType == 1
            ? dx * dx + dz * dz <= m_bedDiameter * m_bedDiameter * 0.25f
            : std::abs(dx) <= m_bedWidth * 0.5f && std::abs(dz) <= m_bedDepth * 0.5f) {
      plateIndex = p;
      return true;
    }
  }
  return false;
}

void RhiViewport::updatePlateIconHover(const QPointF &position)
{
  int plate = -1;
  int icon = -1;
  const bool hit = plateIconAt(position, plate, icon);
  // Q2: early-exit on "hover TARGET unchanged" (not "still hitting"): a
  // miss normalizes to (-1, -1), so moving the mouse across empty bed no
  // longer rebuilds the quad batch / latches sync-dirty / re-emits hover.
  // Contract locked by PrepareSceneDataTests.
  if (!PrepareSceneData::plateIconHoverTargetChanged(m_hoverPlateIndex,
                                                     m_hoverPlateIconId,
                                                     hit, plate, icon))
    return;
  m_hoverPlateIndex = hit ? plate : -1;
  m_hoverPlateIconId = hit ? icon : -1;
  if (hit) {
    m_hoverPlateIconPx = position;
    m_plateIconHover = QVariantMap{
        {QStringLiteral("plate"), plate},
        {QStringLiteral("icon"), icon},
        {QStringLiteral("x"), position.x()},
        {QStringLiteral("y"), position.y()}};
    setCursor(QCursor(Qt::PointingHandCursor));
  } else {
    m_plateIconHover.clear();
    unsetCursor();
  }
  emit plateIconHoverChanged();
  refreshPlateIconQuads();
}


QMatrix4x4 RhiViewport::cameraMvp(float aspect) const
{
  return m_camera.projMatrix(aspect) * m_camera.viewMatrix();
}

namespace {
QVector4D previewFitHint(const OWzx::PreviewPayloadSnapshot &snapshot)
{
  const auto makeHint = [](float minX, float minY, float minZ,
                           float maxX, float maxY, float maxZ) {
    const QVector3D lo(minX, minY, minZ);
    const QVector3D hi(maxX, maxY, maxZ);
    const auto center = (lo + hi) * 0.5f;
    const float radius = (hi - lo).length() * 0.5f;
    if (!(minX <= maxX && minY <= maxY && minZ <= maxZ) || !std::isfinite(radius)
        || !std::isfinite(center.x()) || !std::isfinite(center.y()) || !std::isfinite(center.z()))
      return QVector4D{};
    return QVector4D(center, std::max(10.f, radius));
  };
  if (snapshot.package && snapshot.package->hasSceneBounds) {
    const auto &pkg = *snapshot.package;
    return makeHint(pkg.sceneMinX, pkg.sceneMinY, pkg.sceneMinZ,
                    pkg.sceneMaxX, pkg.sceneMaxY, pkg.sceneMaxZ);
  }

  const QByteArray &bytes = snapshot.packedGcv1Data;
  if (bytes.size() < 8 || std::memcmp(bytes.constData(), "GCV1", 4) != 0)
    return {};
  int count;
  std::memcpy(&count, bytes.constData() + 4, 4);
  if (count <= 0 || count > (bytes.size() - 8) / qsizetype(sizeof(OWzx::PreviewPackedSegment)))
    return {};

  float minX = std::numeric_limits<float>::max();
  float minY = minX, minZ = minX;
  float maxX = -minX, maxY = -minX, maxZ = -minX;
  const auto include = [&](float x, float y, float z) {
    if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z))
      return;
    minX = std::min(minX, x);
    minY = std::min(minY, y);
    minZ = std::min(minZ, z);
    maxX = std::max(maxX, x);
    maxY = std::max(maxY, y);
    maxZ = std::max(maxZ, z);
  };
  for (int i = 0; i < count; ++i) {
    OWzx::PreviewPackedSegment segment;
    std::memcpy(&segment, bytes.constData() + 8 + i * sizeof(segment), sizeof(segment));
    include(segment.x1, segment.z1, -segment.y1);
    include(segment.x2, segment.z2, -segment.y2);
  }
  return makeHint(minX, minY, minZ, maxX, maxY, maxZ);
}
} // namespace

void RhiViewport::fitPreviewCameraToData()
{
  if (m_canvasType != CanvasPreview)
    return;

  const auto snap = currentPreviewSnapshot();
  const auto revision = snap ? snap->geometryRevision : 0;
  const bool plateChanged = m_previewFitPlateIndex != m_currentPlateIndex
                            || m_previewFitPrintIndex != m_currentPlatePrintIndex;
  if (!plateChanged && m_previewFitGeometryRevision == revision)
    return;

  const QVector4D hint = snap ? previewFitHint(*snap) : QVector4D{};
  m_previewFitGeometryRevision = revision;
  m_previewFitPlateIndex = m_currentPlateIndex;
  m_previewFitPrintIndex = m_currentPlatePrintIndex;
  if (!plateChanged && (hint - m_previewFitHint).lengthSquared() <= 1.e-6f)
    return;

  m_previewFitHint = hint;
  if (hint.w() > 0.f) {
    m_camera.fitView(hint.x(), hint.y(), hint.z(), hint.w());
    m_cameraDirty = true;
  } else {
    // An unsliced plate, a pending result or invalid geometry must never
    // inherit the previous plate's cached bounds.
    fitPlate(m_currentPlateIndex);
  }
}

void RhiViewport::updatePickingMetadata()
{
  const auto snap = currentSceneSnapshot();
  const quint64 snapRev = snap ? snap->revision : 0;
  if (m_pickSnapshotRevision == snapRev && m_pickSceneGeneration == m_sceneGeneration)
    return;

  QList<int> activeObjectIndices;
  activeObjectIndices.reserve(m_activePlateObjectIndices.size());
  for (const QVariant &value : m_activePlateObjectIndices)
    activeObjectIndices.append(value.toInt());

  m_pickScene.setPlateContext(m_currentPlateIndex, m_plateCount, activeObjectIndices);
  m_pickScene.setBed(m_bedWidth, m_bedDepth, m_bedOriginX, m_bedOriginY,
                     m_bedShapeType, m_bedDiameter);
  m_pickScene.clearDirtyFlags();

  m_pickBatches = snap
      ? snap->toMetadataBatches(activeObjectIndices, m_canvasType != CanvasAssembleView,
                                m_canvasType == CanvasView3D ? m_currentPlateIndex : -1)
      : QList<PrepareSceneData::ModelBatch>{};
  m_pickSnapshotRevision = snapRev;
  m_pickSceneGeneration = m_sceneGeneration;
}

ObjectPicking::Hit RhiViewport::pickSnapshotRay(const QVector3D &rayOrigin,
                                                const QVector3D &rayDirection,
                                                bool allowAabbFallback) const
{
  const auto snap = currentSceneSnapshot();
  if (!snap || snap->isEmpty())
    return {};
  const int preparePlate = m_canvasType == CanvasView3D ? m_currentPlateIndex : -1;
  QList<int> activeObjectIndices;
  if (m_canvasType != CanvasAssembleView && !(preparePlate >= 0 && snap->instancePlates)) {
    activeObjectIndices.reserve(m_activePlateObjectIndices.size());
    for (const QVariant &value : m_activePlateObjectIndices)
      activeObjectIndices.append(value.toInt());
  }
  return snap->pick(rayOrigin, rayDirection, activeObjectIndices,
                    m_canvasType != CanvasAssembleView, allowAabbFallback, preparePlate);
}

ObjectPicking::Hit RhiViewport::pickHitAt(const QPointF &position, bool allowAabbFallback)
{
  updatePickingMetadata();
  if (width() <= 1.0 || height() <= 1.0)
    return {};

  const QSize viewSize{std::max(1, int(width())), std::max(1, int(height()))};
  const float aspect = float(viewSize.width()) / float(viewSize.height());
  auto [rayOrigin, rayDirection] = GizmoMath::computeRay(
      float(position.x()), float(position.y()),
      viewSize,
      m_camera.projMatrix(aspect),
      m_camera.viewMatrix());

  return pickSnapshotRay(rayOrigin, rayDirection, allowAabbFallback);
}

int RhiViewport::pickSourceObjectAt(const QPointF &position, bool allowAabbFallback)
{
  return pickHitAt(position, allowAabbFallback).sourceObjectIndex;
}

QVariantMap RhiViewport::pickSurfaceAt(qreal screenX, qreal screenY) const
{
  if (width() <= 1.0 || height() <= 1.0)
    return {};

  const auto snap = currentSceneSnapshot();
  if (!snap || snap->isEmpty())
    return {};

  const QSize viewSize{std::max(1, int(width())), std::max(1, int(height()))};
  const float aspect = float(viewSize.width()) / float(viewSize.height());
  const auto [rayOrigin, rayDirection] = GizmoMath::computeRay(
      float(screenX), float(screenY), viewSize,
      m_camera.projMatrix(aspect), m_camera.viewMatrix());

  const auto hit = pickSnapshotRay(rayOrigin, rayDirection, /*allowAabbFallback=*/false);
  if (!hit.isValid() || hit.normal.lengthSquared() <= 1e-6f)
    return {};

  const QVector3D unshifted = hit.position - snap->plateShift;
  const QVector3D slicerPos(unshifted.x(), -unshifted.z(), unshifted.y());
  const QVector3D slicerNormal =
      QVector3D(hit.normal.x(), -hit.normal.z(), hit.normal.y()).normalized();
  if (!std::isfinite(slicerPos.x()) || !std::isfinite(slicerPos.y()) || !std::isfinite(slicerPos.z())
      || !std::isfinite(slicerNormal.x()) || !std::isfinite(slicerNormal.y())
      || !std::isfinite(slicerNormal.z()) || slicerNormal.lengthSquared() <= 1e-6f)
    return {};

  return {
      {QStringLiteral("valid"), true},
      {QStringLiteral("sourceObjectIndex"), hit.sourceObjectIndex},
      {QStringLiteral("instanceIndex"), hit.instanceIndex},
      {QStringLiteral("volumeIndex"), hit.volumeIndex},
      {QStringLiteral("position"), slicerPos},
      {QStringLiteral("normal"), slicerNormal},
  };
}

ViewportContextHit RhiViewport::classifyContextAt(const QPointF &position)
{
  ViewportContextHit result;
  result.popupPosition = position;
  updatePickingMetadata();
  if (width() <= 1.0 || height() <= 1.0) {
    result.target = ViewportContextTarget::Empty;
    return result;
  }

  const QSize viewSize{std::max(1, int(width())), std::max(1, int(height()))};
  const float aspect = float(viewSize.width()) / float(viewSize.height());
  const auto [rayOrigin, rayDirection] = GizmoMath::computeRay(
      float(position.x()), float(position.y()), viewSize,
      m_camera.projMatrix(aspect), m_camera.viewMatrix());
  const ObjectPicking::Hit objectHit = pickSnapshotRay(rayOrigin, rayDirection);
  if (objectHit.isValid()) {
    result.target = ViewportContextTarget::Part;
    result.sourceObjectIndex = objectHit.sourceObjectIndex;
    result.volumeIndex = objectHit.volumeIndex;
    result.instanceIndex = objectHit.instanceIndex;
    result.plateIndex = m_pickScene.currentPlateIndex();
    if (m_canvasType == CanvasView3D) {
      const auto snap = currentSceneSnapshot();
      if (snap && snap->instancePlates)
        result.plateIndex = snap->instancePlates->value({result.sourceObjectIndex, result.instanceIndex}, -1);
    }
    return result;
  }

  if (std::abs(rayDirection.y()) <= 1e-6f) {
    result.target = ViewportContextTarget::Empty;
    return result;
  }
  const float groundDistance = -rayOrigin.y() / rayDirection.y();
  if (groundDistance < 0.0f) {
    result.target = ViewportContextTarget::Empty;
    return result;
  }
  const QVector3D groundPoint = rayOrigin + rayDirection * groundDistance;
  if (m_showWipeTower && m_wipeTowerWidth > 0.0f && m_wipeTowerDepth > 0.0f
      && groundPoint.x() >= m_wipeTowerX - m_wipeTowerWidth * 0.5f
      && groundPoint.x() <= m_wipeTowerX + m_wipeTowerWidth * 0.5f
      && groundPoint.z() >= m_wipeTowerZ - m_wipeTowerDepth * 0.5f
      && groundPoint.z() <= m_wipeTowerZ + m_wipeTowerDepth * 0.5f) {
    result.target = ViewportContextTarget::Suppressed;
    return result;
  }
  if (m_pickScene.containsCurrentPlatePoint(groundPoint.x(), groundPoint.z())) {
    result.target = ViewportContextTarget::Plate;
    result.plateIndex = m_pickScene.currentPlateIndex();
  } else {
    result.target = ViewportContextTarget::Empty;
  }
  return result;
}

// ===========================================================================
// SEL-MODIFIERS-RECT: rubber-band rectangle selection (upstream
// GLSelectionRectangle + GLCanvas3D.cpp:4136-4145/4255-4260/4384-4391).
// Geometry stays C++-owned: the viewport projects the visible pick-scene
// batches, QML only draws the band and forwards the finished stroke.
// ===========================================================================
QRectF RhiViewport::projectBoundsToScreenRect(
    const PrepareSceneData::ModelBounds &bounds,
    const QMatrix4x4 &viewProjection,
    const QSizeF &viewportSize)
{
  // GLSelectionRectangle::contains (GLSelectionRectangle.cpp:33-49): project
  // sample points into screen space and keep the enclosing rectangle. The 8
  // bounds corners sample the object's extent. Screen Y grows downward --
  // same convention as projectWorldToScreen(). Corners behind the camera
  // (w <= 0) are skipped so a partially clipped object does not fold the
  // rect across the viewport.
  if (viewportSize.isEmpty())
    return QRectF();

  const float corners[8][3] = {
      {bounds.minX, bounds.minY, bounds.minZ},
      {bounds.maxX, bounds.minY, bounds.minZ},
      {bounds.minX, bounds.maxY, bounds.minZ},
      {bounds.minX, bounds.minY, bounds.maxZ},
      {bounds.maxX, bounds.maxY, bounds.minZ},
      {bounds.maxX, bounds.minY, bounds.maxZ},
      {bounds.minX, bounds.maxY, bounds.maxZ},
      {bounds.maxX, bounds.maxY, bounds.maxZ}};

  float minX = 0.0f, minY = 0.0f, maxX = 0.0f, maxY = 0.0f;
  bool any = false;
  for (const auto &corner : corners) {
    const QVector4D clip = viewProjection * QVector4D(corner[0], corner[1], corner[2], 1.0f);
    if (clip.w() <= 0.0f)
      continue;
    const QVector3D ndc = clip.toVector3D() / clip.w();
    const float sx = float((ndc.x() * 0.5 + 0.5) * viewportSize.width());
    const float sy = float((1.0 - (ndc.y() * 0.5 + 0.5)) * viewportSize.height());
    if (!any) {
      minX = maxX = sx;
      minY = maxY = sy;
      any = true;
    } else {
      minX = std::min(minX, sx);
      minY = std::min(minY, sy);
      maxX = std::max(maxX, sx);
      maxY = std::max(maxY, sy);
    }
  }
  if (!any)
    return QRectF();
  return QRectF(QPointF(minX, minY), QPointF(maxX, maxY));
}

bool RhiViewport::rectHitsProjectedBounds(const QRectF &rect, const QRectF &screenBounds)
{
  // The upstream picking pass selects a volume when ANY of its rendered
  // pixels falls inside the rectangle (GLCanvas3D.cpp:7019-7030). The
  // projected-bounds approximation keeps that partial-overlap semantics; a
  // degenerate (click-sized) band still behaves like the upstream 1x1 pixel
  // fallback (GLCanvas3D.cpp:6899-6900).
  if (screenBounds.isEmpty())
    return false;
  return rect.intersects(screenBounds);
}

void RhiViewport::updateSelectionRubberBand(const QPointF &position)
{
  QRectF rect(m_rectSelectStart, position);
  rect = rect.normalized();
  if (!m_selectionRubberBandActive || rect != m_selectionRubberBand) {
    m_selectionRubberBand = rect;
    m_selectionRubberBandActive = true;
    emit selectionRubberBandChanged();
  }
  update();
}

QVariantList RhiViewport::containedRectangleSelectionSources(const QRectF &rect)
{
  QVariantList contained;
  if (width() <= 1.0 || height() <= 1.0)
    return contained;

  updatePickingMetadata();
  const QSizeF viewportSize(width(), height());
  const float aspect = float(width()) / float(height());
  const QMatrix4x4 viewProjection = cameraMvp(aspect);
  for (const PrepareSceneData::ModelBatch &batch : m_pickBatches) {
    if (batch.sourceObjectIndex < 0 || contained.contains(QVariant(batch.sourceObjectIndex)))
      continue;
    const QRectF screenBounds =
        projectBoundsToScreenRect(batch.bounds, viewProjection, viewportSize);
    if (rectHitsProjectedBounds(rect, screenBounds))
      contained.append(batch.sourceObjectIndex);
  }
  return contained;
}

