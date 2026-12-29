// X3 (ObjectList::boolean combine): the CSGMesh headers pull oneTBB, whose
// profiling.h uses `emit` as an identifier - Qt's empty `emit` macro (defined
// by ProjectService.h -> QObject and every Qt header after it) breaks it
// (C2059 inside tbb/profiling.h). This file cannot use the CameraStream.cpp-
// style `#undef emit` (it writes `emit projectChanged()` throughout), so the
// TBB-touching headers are included BEFORE any Qt-bearing header instead.
#include <libslic3r/Point.hpp>                          // Transform3f/Eigen aliases
#include <libslic3r/Emboss.hpp>                         // Emboss::create_transformation_onto_surface
#include <libslic3r/CSGMesh/ModelToCSGMesh.hpp>        // X3: model_to_csgmesh
#include <libslic3r/CSGMesh/PerformCSGMeshBooleans.hpp> // X3: mcut CSG union

#include "core/services/ProjectService.h"
#include "core/services/project/ProjectServiceInternal.h"
#include "core/model/PartPlateGridLayout.h"
#include "core/services/CadParametricService.h"
#include "core/rendering/SceneRenderStore.h"
#include "core/services/StepMeshPrompt.h"

#include "core/util/PrintableArea.h"  // owzx::flatPointCoords (MP8 bed geometry parse)

#include "core/services/PresetService.h"  // G-13: project-embedded presets

#include <QFileInfo>
#include <QFile>
#include <QDir>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QDebug>
#include <QVariant>
#include <QSet>
#include <QRegularExpression>
#include <QTextStream>
#include <QTemporaryDir>
#include <QUrl>
#include <QTemporaryFile>
#include <QDataStream>
#include <QImage>
#include <QPainter>
#include <QBuffer>
#include <QThread>
#include <algorithm>
#include <map>
#include <QMetaObject>
#include <QPointer>
#include <QCoreApplication>
#include <QDateTime>
#include <QFutureWatcher>
#include <QtConcurrent/QtConcurrentRun>
#include <limits>
#include <cstdint>
#include <set>
#include <unordered_set>
#include <QtMath>
#include <cmath>

#include <libslic3r/Model.hpp>
#include <libslic3r/Preset.hpp>  // G-13: project-embedded presets
#include <libslic3r/Utils.hpp>
#include <libslic3r/TriangleMesh.hpp>
#include <libslic3r/TriangleMeshDeal.hpp>
#include <libslic3r/TriangleSelector.hpp>
#include <libslic3r/QuadricEdgeCollapse.hpp>
#include <libslic3r/Format/3mf.hpp>
#include <libslic3r/Format/bbs_3mf.hpp>
#include <libslic3r/Format/DRC.hpp>
#include <libslic3r/Format/STL.hpp>
#include <libslic3r/PrintConfig.hpp>
#include <libslic3r/Emboss.hpp>
#include <libslic3r/TextConfiguration.hpp>
#include <libslic3r/Orient.hpp>
#include <libslic3r/ModelArrange.hpp>
#include <libslic3r/Arrange.hpp>
#include <libslic3r/ClipperUtils.hpp>
#include <libslic3r/GCode/WipeTower.hpp>
#include <libslic3r/TriangleMeshSlicer.hpp>
#include <libslic3r/MeshBoolean.hpp>
#include <libslic3r/Geometry.hpp>
#include <libslic3r/CutUtils.hpp>
#include <libslic3r/Semver.hpp>
#include <libslic3r/SLA/Hollowing.hpp>   // Phase HOLLOW: sla::DrainHole for hollow gizmo
#include <libslic3r/miniz_extension.hpp>  // Phase 97: open_zip_reader/close_zip_reader for thumbnail extraction
#include <cstring> // memcpy

// Phase 97 (THUMBRT-01): forward declaration -- the definition (with full
// root-cause writeup) is below near qimageToThumbnailData. The model-load
// read blocks (loadFile/loadProject) call it before the definition site.

using namespace OWzx::ProjectInternal;


// ── 文字浮雕 volume（对齐上游 GLGizmoText）──

// Phase 144 (EMB-01/02): emboss font + height/depth setters. Forwarded from
// EditorViewModel Q_PROPERTYs before addTextVolume runs. Replaces the pre-Phase-144
// hardcoded arial.ttf / 10mm / 2mm defaults; values persist for the next addTextVolume.
void ProjectService::setEmbossFont(const QString &fontPath)
{
  m_embossFontPath = fontPath.toStdString();
}

void ProjectService::setEmbossHeight(float mm)
{
  if (mm > 0.0f)
    m_embossHeight = mm;
}

void ProjectService::setEmbossDepth(float mm)
{
  if (mm > 0.0f)
    m_embossDepth = mm;
}

// Phase 158 (EMBO-F01): style axes setters. boldness + italic map to FontProp
// fields and reach text2shapes; use-surface + curve-projection are persisted
// into TextConfiguration for round-trip (geometry deformation deferred — see
// the upstream-gap note in the header).
void ProjectService::setEmbossBoldness(float boldness)
{
  // Clamp to a sane range; upstream boldness is a width delta in mm.
  m_embossBoldness = (boldness < 0.0f) ? 0.0f : (boldness > 2.0f ? 2.0f : boldness);
}

void ProjectService::setEmbossItalic(bool italic) { m_embossItalic = italic; }
void ProjectService::setEmbossUseSurface(bool useSurface) { m_embossUseSurface = useSurface; }
void ProjectService::setEmbossCurveProjection(bool curveProjection) { m_embossCurveProjection = curveProjection; }

// Phase 144 (EMB-01): enumerate system fonts via upstream Emboss. Wraps
// Slic3r::Emboss::get_font_list_by_enumeration (Windows registry-based) +
// get_font_list_by_folder fallback. Returns a QVariantList of {family, path}
// pairs for QML consumption. Each call re-enumerates (cheap on Windows due
// to registry cache).
QVariantList ProjectService::embossFontList() const
{
  QVariantList result;
  try
  {
    // Upstream prefers registry enumeration on Windows, folder scan elsewhere.
    // The combined get_font_list() merges both.
    Slic3r::EmbossStyles fonts = Slic3r::Emboss::get_font_list();
    result.reserve(static_cast<int>(fonts.size()));
    for (const auto &style : fonts)
    {
      QVariantMap entry;
      entry.insert(QStringLiteral("family"), QString::fromUtf8(style.name.c_str()));
      entry.insert(QStringLiteral("path"), QString::fromUtf8(style.path.c_str()));
      result.append(entry);
    }
  }
  catch (...)
  {
    // Swallow — font enumeration must never crash the app; the caller falls
    // back to the hardcoded arial.ttf path when the list is empty.
  }
  return result;
}

namespace {
// polygons2model() returns the glyph mesh in *shape units* (font units times
// 1/SHAPE_SCALE, i.e. ~1e6 per mm at a 2 mm font size). Upstream
// (EmbossJob.cpp try_create_mesh) projects with depth/scale and then applies
// Eigen::Scaling(scale), scale = get_text_shape_scale(), to land in
// millimetres. Without it a 2 mm "AB" came out ~2.6 km wide and the object
// vanished from the viewport (FB-R4-05).
indexed_triangle_set embossTextMesh(const Slic3r::ExPolygons &shape,
                                    const Slic3r::FontProp &fontProp,
                                    const Slic3r::Emboss::FontFileWithCache &font,
                                    double depthMm)
{
  const double scale = Slic3r::Emboss::get_text_shape_scale(fontProp, *font.font_file);
  auto projectZ = std::make_unique<Slic3r::Emboss::ProjectZ>(depthMm / scale);
  const Slic3r::Transform3d toMillimetres{Eigen::Scaling(scale)};
  Slic3r::Emboss::ProjectTransform project(std::move(projectZ), toMillimetres);
  return Slic3r::Emboss::polygons2model(shape, project);
}
} // namespace
namespace
{
// Default emboss font when the user picked none. Upstream's default style
// is the system GUI font (wxSYS_DEFAULT_GUI_FONT), Microsoft YaHei on
// Chinese Windows, so CJK text renders; Arial has no CJK glyphs.
std::string defaultEmbossFontPath()
{
#ifdef _WIN32
  if (QFileInfo::exists(QStringLiteral("C:/Windows/Fonts/msyh.ttc")))
    return "C:/Windows/Fonts/msyh.ttc";
  return "C:/Windows/Fonts/arial.ttf";
#elif defined(__APPLE__)
  // macOS (EMB-01 port): the default text is CJK ("浮雕文字"), so probe
  // CJK-capable system fonts FIRST — Latin-only fonts (Arial) return empty
  // contours through stb_truetype and the emboss renders nothing.
  // PingFang.ttc is stock on every macOS since 10.11; STHeiti / Hiragino
  // Sans GB / Songti are older or Supplemental fallbacks.
  if (QFileInfo::exists(QStringLiteral("/System/Library/Fonts/PingFang.ttc")))
    return "/System/Library/Fonts/PingFang.ttc";
  if (QFileInfo::exists(QStringLiteral("/System/Library/Fonts/STHeiti Medium.ttc")))
    return "/System/Library/Fonts/STHeiti Medium.ttc";
  if (QFileInfo::exists(QStringLiteral("/System/Library/Fonts/Hiragino Sans GB.ttc")))
    return "/System/Library/Fonts/Hiragino Sans GB.ttc";
  if (QFileInfo::exists(QStringLiteral("/System/Library/Fonts/Supplemental/Songti.ttc")))
    return "/System/Library/Fonts/Supplemental/Songti.ttc";
  if (QFileInfo::exists(QStringLiteral("/System/Library/Fonts/Supplemental/Arial.ttf")))
    return "/System/Library/Fonts/Supplemental/Arial.ttf";
  return {};
#else
  return "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf";
#endif
}
} // namespace

bool ProjectService::addTextVolume(int objectIndex, const QString &text)
{
  // Phase 145 (EMB-03): thin wrapper around performEmbossVolumeAdd so the
  // synchronous Q_INVOKABLE path and the async path share one implementation.
  QString errMsg;
  const bool ok = performEmbossVolumeAdd(objectIndex, text, errMsg);
  if (!ok)
    lastError_ = errMsg;
  return ok;
}

// Phase 155 (CLOS-02): attach upstream `TextConfiguration` to a freshly created
// emboss volume. Upstream `store_bbs_3mf` (Format/bbs_3mf.cpp:7885-7887) writes
// the `<slic3rpe:text ...>` block automatically when `volume->text_configuration`
// has a value, and the upstream reader populates `text_configuration` on load
// (bbs_3mf.cpp:3461/4072/4084) — so persisting here is sufficient to round-trip
// editable-text metadata.
//
// `depth` is intentionally NOT stored in FontProp (it is a projection property
// upstream, not a FontProp field). Depth round-trips via the mesh Z extent
// (polygons2model already baked depth into the geometry, persisted as
// MODEL_PART). We additionally surface the depth intent in the volume name
// suffix as an in-session affordance.
void ProjectService::attachEmbossMetadata(void *volume, const QString &text,
                                              const std::string &fontPath,
                                              float height, float depth,
                                              float boldness, bool italic)
{
  auto *vol = static_cast<Slic3r::ModelVolume *>(volume);
  if (!vol)
    return;

  // Derive a human-readable font family name from the path (basename without
  // extension). Used both as EmbossStyle::name and FontProp::family — the
  // family field is the upstream "additional data about font to be able to
  // find substitution when same font is not installed" hint.
  QString familyName = QString::fromStdString(fontPath.empty()
      ? std::string("arial")
      : fontPath);
  const int slash = familyName.lastIndexOf('/');
  const int bslash = familyName.lastIndexOf('\\');
  const int cut = std::max(slash, bslash);
  if (cut >= 0)
    familyName = familyName.mid(cut + 1);
  const int dot = familyName.lastIndexOf('.');
  if (dot > 0)
    familyName = familyName.left(dot);

  Slic3r::TextConfiguration tc;
  tc.text = text.toStdString();
  tc.style.name = familyName.toStdString();
  tc.style.path = fontPath;
  tc.style.type = Slic3r::EmbossStyle::Type::file_path;
  tc.style.prop.size_in_mm = (height > 0.0f) ? height : 10.0f;
  tc.style.prop.family = familyName.toStdString();
  // Phase 158 (EMBO-F01): persist boldness + italic (skew) so the style
  // round-trips through the <slic3rpe:text> block. These are real FontProp
  // fields upstream — read back into the loaded volume's text_configuration
  // automatically by the 3MF reader.
  tc.style.prop.boldness = boldness;
  if (italic)
    tc.style.prop.skew = 0.4;

  vol->text_configuration = std::move(tc);
}

// Phase 145 (EMB-03): worker-side implementation. Runs the (potentially slow)
// text2shapes + polygons2model pipeline. Safe to call from a Qt Concurrent
// worker — does NOT touch Qt signals directly (caller is responsible for
// routing the result back to the GUI thread). The model_ pointer is owned by
// the GUI thread; callers must guarantee no concurrent model_ mutation while
// this runs (the async path enforces this by serializing via a single in-flight
// cancel flag + canceling prior jobs).
bool ProjectService::performEmbossVolumeAdd(int objectIndex, const QString &text, QString &errMsg)
{
  if (objectIndex < 0 || objectIndex >= objectNames_.size())
  {
    errMsg = tr("添加文字失败：对象索引无效");
    return false;
  }
  if (text.isEmpty())
  {
    errMsg = tr("添加文字失败：文字内容为空");
    return false;
  }

  if (model_ && size_t(objectIndex) < model_->objects.size() &&
      model_->objects[size_t(objectIndex)])
  {
    try
    {
      // Phase 144 (EMB-01): font loading. Was hardcoded to arial.ttf; now uses
      // the user-selected font path from m_embossFontPath (set via setEmbossFont
      // from QML). Falls back to a known system font if no path is set. The
      // upstream Emboss::create_font_file wraps stb_truetype (no external
      // freetype dependency), so this stays self-contained.
      const std::string fontPath = m_embossFontPath.empty()
          ? defaultEmbossFontPath()
          : m_embossFontPath;
      auto font_file = Slic3r::Emboss::create_font_file(fontPath.c_str());
      if (!font_file)
      {
        errMsg = tr("添加文字失败：无法加载字体");
        return false;
      }

      Slic3r::Emboss::FontFileWithCache font_cache(std::move(font_file));

      // Phase 144 (EMB-02): parameterize font properties from the EditorViewModel
      // Q_PROPERTYs (embossHeight + embossDepth). Was hardcoded 10mm/2mm; now
      // driven by user input (defaults remain 10mm/2mm for backwards compat).
      Slic3r::FontProp font_prop;
      font_prop.size_in_mm = static_cast<double>(m_embossHeight > 0.0f ? m_embossHeight : 10.0f);
      // Phase 158 (EMBO-F01): boldness + italic now wire to upstream FontProp
      // fields and deform glyphs in text2shapes (was hardcoded 0.0f / no skew).
      font_prop.boldness = m_embossBoldness;
      if (m_embossItalic)
        font_prop.skew = 0.4;  // upstream skew is an x:y ratio; 0.4 ≈ visible italic

      // 3. 文字 → 2D 多边形
      auto shapes = Slic3r::Emboss::text2shapes(font_cache, text.toUtf8().constData(), font_prop);
      if (shapes.expolygons.empty())
      {
        errMsg = tr("添加文字失败：字体渲染返回空结果");
        return false;
      }

      // Phase 144 (EMB-02): depth from m_embossDepth Q_PROPERTY (was hardcoded 2.0).
      const double depth = static_cast<double>(m_embossDepth > 0.0f ? m_embossDepth : 2.0f);
      auto its = embossTextMesh(shapes.expolygons, font_prop, font_cache, depth);

      if (its.vertices.empty())
      {
        errMsg = tr("添加文字失败：网格生成失败");
        return false;
      }

      Slic3r::TriangleMesh mesh(std::move(its));
      auto *newVol = model_->objects[size_t(objectIndex)]->add_volume(std::move(mesh), Slic3r::ModelVolumeType::MODEL_PART);
      if (newVol)
      {
        const QString volName = text.length() > 12 ? text.left(12) + "..." : text;
        newVol->name = volName.toStdString();
        newVol->set_type(Slic3r::ModelVolumeType::MODEL_PART);
        // Attach editable-text metadata so the volume round-trips through 3MF
        // and reports ProjectVolumeType::TextEmboss via ModelVolume::is_text().
        attachEmbossMetadata(newVol, text, fontPath, m_embossHeight, m_embossDepth,
                             m_embossBoldness, m_embossItalic);
        errMsg.clear();
        return true;
      }
    }
    catch (const std::exception &e)
    {
      errMsg = QString::fromUtf8(e.what());
      return false;
    }
  }

  errMsg = tr("添加文字失败：模型对象无效");
  return false;
}

// Phase 145 (EMB-03): async emboss. Spawns a Qt Concurrent worker that runs
// the text2shapes + polygons2model pipeline OFF the GUI thread (these libslic3r
// calls are pure compute and thread-safe — they don't touch Qt or model_).
// Only the final add_volume (which mutates model_) is dispatched back to the
// GUI thread via a queued signal. A second invocation auto-cancels the prior
// job (typing fast does not pile up stale merges). Mirrors the
// QtConcurrent::run + std::atomic_bool pattern from loadModelFromPath.
void ProjectService::addTextVolumeAsync(int objectIndex, const QString &text)
{
  // Cancel any in-flight job + install a fresh flag for this invocation.
  if (m_embossCancelFlag)
    m_embossCancelFlag->store(true);
  m_embossCancelFlag = std::make_shared<std::atomic_bool>(false);
  const auto cancelFlag = m_embossCancelFlag;
  // Object indices can be reused while the worker is building the mesh.
  const quint64 hostId = objectStableId(objectIndex);
  const QPointer<ProjectService> receiver(this);

  // Snapshot the inputs the worker reads so they cannot race with a setter
  // mid-flight. (m_embossFontPath/Height/Depth + the Phase 158 style axes are
  // simple value types.)
  const std::string fontPath = m_embossFontPath;
  const float height = m_embossHeight;
  const float depth = m_embossDepth;
  // Phase 158 (EMBO-F01): snapshot the new style axes too so the worker reads
  // a consistent set (was hardcoded 0.0f boldness / no italic in the worker).
  const float boldness = m_embossBoldness;
  const bool italic = m_embossItalic;

  struct EmbossResult {
    QString errMsg;
    std::shared_ptr<Slic3r::TriangleMesh> mesh;
  };

  auto *watcher = new QFutureWatcher<EmbossResult>(this);
  connect(this, &QObject::destroyed, watcher, [cancelFlag] {
    if (cancelFlag)
      cancelFlag->store(true);
  });
  connect(watcher, &QFutureWatcherBase::finished, this,
          [receiver, watcher, objectIndex, hostId, text, cancelFlag, fontPath, height, depth, boldness, italic]() {
            watcher->deleteLater();
            if (!receiver)
              return;
            // If a newer job has started since, drop this result (stale).
            if (cancelFlag && cancelFlag->load())
              return;
            auto future = watcher->future();
            const EmbossResult res = (!future.isCanceled() && future.resultCount() > 0)
                ? future.takeResult()
                : EmbossResult{QStringLiteral("canceled"), {}};
            const bool ok = static_cast<bool>(res.mesh);
            if (!ok)
            {
              if (res.errMsg != QStringLiteral("canceled"))
                emit receiver->embossVolumeFailed(res.errMsg);
              return;
            }
            if (!hostId || receiver->objectStableId(objectIndex) != hostId)
            {
              emit receiver->embossVolumeFailed(tr("Text volume update failed: invalid object index"));
              return;
            }
            const QString volName = text.length() > 12 ? text.left(12) + "..." : text;
            // Attach the worker-produced mesh to the model on the GUI thread.
            if (receiver->model_ && size_t(objectIndex) < receiver->model_->objects.size() &&
                receiver->model_->objects[size_t(objectIndex)] && res.mesh)
            {
              auto *newVol = receiver->model_->objects[size_t(objectIndex)]->add_volume(
                  std::move(*res.mesh), Slic3r::ModelVolumeType::MODEL_PART);
              if (newVol)
              {
                newVol->name = volName.toStdString();
                newVol->set_type(Slic3r::ModelVolumeType::MODEL_PART);
                // Phase 155 (CLOS-02): attach editable-text metadata so the volume
                // round-trips through 3MF as a re-editable TextEmboss. Uses the
                // captured fontPath/height/depth snapshot from the async call.
                receiver->attachEmbossMetadata(newVol, text, fontPath, height, depth,
                                                boldness, italic);
                emit receiver->embossVolumeAdded(objectIndex, volName);
                emit receiver->projectChanged();
                return;
              }
            }
            emit receiver->embossVolumeFailed(QStringLiteral("model attach failed"));
          }, Qt::QueuedConnection);

  watcher->setFuture(QtConcurrent::run([text, cancelFlag, fontPath, height, depth, boldness, italic]() -> EmbossResult
                    {
      // Worker thread: heavy text2shapes + polygons2model. No Qt signals,
      // no model_ mutation, no Qt-event-loop touch.
      EmbossResult res;

      if (cancelFlag && cancelFlag->load())
      {
        res.errMsg = QStringLiteral("canceled");
      }
      else
      {
        try
        {
          const std::string &fp = fontPath.empty()
              ? defaultEmbossFontPath()
              : fontPath;
          auto font_file = Slic3r::Emboss::create_font_file(fp.c_str());
          if (!font_file)
          {
            res.errMsg = QStringLiteral("font load failed");
          }
          else
          {
            Slic3r::Emboss::FontFileWithCache font_cache(std::move(font_file));
            Slic3r::FontProp font_prop;
            font_prop.size_in_mm = static_cast<double>(height > 0.0f ? height : 10.0f);
            // Phase 158 (EMBO-F01): boldness + italic snapshot-fed (was hardcoded).
            font_prop.boldness = boldness;
            if (italic)
              font_prop.skew = 0.4;
            // Poll cancellation between the two heavy steps (text2shapes can
            // take ~100ms for long text; polygons2model another ~50ms).
            if (cancelFlag && cancelFlag->load())
            {
              res.errMsg = QStringLiteral("canceled");
            }
            else
            {
              auto shapes = Slic3r::Emboss::text2shapes(font_cache, text.toUtf8().constData(), font_prop);
              if (shapes.expolygons.empty())
              {
                res.errMsg = QStringLiteral("text2shapes returned empty");
              }
              else if (cancelFlag && cancelFlag->load())
              {
                res.errMsg = QStringLiteral("canceled");
              }
              else
              {
                const double dz = static_cast<double>(depth > 0.0f ? depth : 2.0f);
                auto its = embossTextMesh(shapes.expolygons, font_prop, font_cache, dz);
                if (its.vertices.empty())
                {
                  res.errMsg = QStringLiteral("polygons2model returned empty");
                }
                else
                {
                  res.mesh = std::make_shared<Slic3r::TriangleMesh>(std::move(its));
                }
              }
            }
          }
        }
        catch (const std::exception &e)
        {
          res.errMsg = QString::fromUtf8(e.what());
        }
      }
      return res;
                    }));
}

void ProjectService::cancelEmbossVolume()
{
  if (m_embossCancelFlag)
    m_embossCancelFlag->store(true);
  m_embossCancelFlag.reset();
}

// ── SVG 浮雕 volume（对齐上游 GLGizmoSVG → Model::read_from_file）──

namespace {
// Read the complete SVG before changing the project. A failed drop must
// never publish an empty object or remove an existing selection.
bool attachSvg(Slic3r::ModelObject &object,
               const QString &path,
               float depthModifier,
               QString &error,
               const Slic3r::Transform3d *surfaceTransform = nullptr)
{
  const QFileInfo file(path);
  if (!file.isFile()) {
    error = ProjectService::tr("添加 SVG 失败：文件不存在");
    return false;
  }
  try {
    const auto svgModel = Slic3r::Model::read_from_file(QDir::toNativeSeparators(path).toStdString());
    if (!svgModel.objects.empty() && svgModel.objects.front()) {
      // Keep all filled contours in one editable ProjectVolumeType::SvgEmboss.
      auto mesh = svgModel.objects.front()->raw_mesh();
      if (!mesh.empty()) {
        if (surfaceTransform != nullptr) {
          // Upstream EmbossJob.cpp:94,974: center in X/Y and seat slightly
          // below Z=0 (SAFE_SURFACE_OFFSET = 0.015 mm) so the embossed volume
          // protrudes cleanly along +Z (mapped to the hit face normal).
          const auto bb = mesh.transformed_bounding_box(Slic3r::Transform3d::Identity());
          const auto center = bb.center();
          mesh.translate(float(-center.x()), float(-center.y()), float(-bb.min.z()));
          if (depthModifier > 0.f && std::abs(depthModifier - 1.f) > 1e-4f)
            mesh.scale(Slic3r::Vec3f(1.f, 1.f, depthModifier));
          mesh.translate(0.f, 0.f, -0.015f);
        }
        auto *volume = object.add_volume(
            std::move(mesh),
            Slic3r::ModelVolumeType::MODEL_PART,
            /*modify_to_center_geometry=*/surfaceTransform == nullptr);
        volume->name = file.completeBaseName().toStdString();
        if (surfaceTransform != nullptr) {
          volume->set_transformation(*surfaceTransform);
          object.invalidate_bounding_box();
        } else if (depthModifier > 0.f && std::abs(depthModifier - 1.f) > 1e-4f) {
          auto transform = volume->get_transformation();
          auto scale = transform.get_scaling_factor();
          scale.z() *= depthModifier;
          transform.set_scaling_factor(scale);
          volume->set_transformation(transform);
          object.invalidate_bounding_box();
        }
        // 3MF stores projection depth in local coordinates. Surface placement
        // bakes depth into the mesh, while bed placement keeps scale on the volume.
        auto &shape = volume->emboss_shape.emplace();
        shape.projection.depth = volume->mesh().bounding_box().size().z();
        error.clear();
        return true;
      }
    }
    error = ProjectService::tr("添加 SVG 失败：无法从文件生成有效几何");
  } catch (const std::exception &e) {
    error = QString::fromUtf8(e.what());
  }
  return false;
}
} // namespace

bool ProjectService::addSvgVolume(int objectIndex, const QString &svgFilePath, float depthModifier)
{
  if (!model_ || objectIndex < 0 || size_t(objectIndex) >= model_->objects.size()
      || !model_->objects[size_t(objectIndex)]) {
    lastError_ = tr("添加 SVG 失败：对象索引无效");
    return false;
  }
  if (!attachSvg(*model_->objects[size_t(objectIndex)], svgFilePath, depthModifier, lastError_))
    return false;
  emit projectChanged();
  return true;
}

// Undoing an append must preserve the original coordinate frame. The ordinary
// ModelObject::delete_volume folds a sole survivor's transform into all instances.
bool ProjectService::takeAddedVolume(int objectIndex, int volumeIndex,
                                  std::shared_ptr<Slic3r::ModelVolume> &part)
{
  if (part || volumeIndex < 1 || objectVolumeCount(objectIndex) != volumeIndex + 1)
    return false;
  auto *object = model_->objects[size_t(objectIndex)];
  auto *volume = object->volumes.back();
  object->volumes.pop_back();
  part.reset(volume);
  object->invalidate_bounding_box();
  Slic3r::save_object_mesh(*object);
  emit projectChanged();
  return true;
}

bool ProjectService::restoreAddedVolume(int objectIndex, int volumeIndex,
                                     std::shared_ptr<Slic3r::ModelVolume> &part)
{
  if (!part || volumeIndex < 1 || objectVolumeCount(objectIndex) != volumeIndex)
    return false;
  auto *object = model_->objects[size_t(objectIndex)];
  // Rebind the parent after other commands may have reconstructed it.
  // ModelVolume copies share their immutable mesh and convex hull.
  object->add_volume(*part);
  part.reset();
  object->invalidate_bounding_box();
  emit projectChanged();
  return true;
}

bool ProjectService::addSvgVolumeOnSurface(int objectIndex,
                                           int instanceIndex,
                                           const QString &svgFilePath,
                                           float depthModifier,
                                           const QVector3D &slicerPos,
                                           const QVector3D &slicerNormal)
{
  if (loading_ || saving_) {
    lastError_ = tr("加载或保存中，无法添加 SVG");
    return false;
  }
  if (!model_ || objectIndex < 0 || size_t(objectIndex) >= model_->objects.size()
      || !model_->objects[size_t(objectIndex)]) {
    lastError_ = tr("添加 SVG 失败：对象索引无效");
    return false;
  }
  auto *object = model_->objects[size_t(objectIndex)];
  if (instanceIndex < 0 || size_t(instanceIndex) >= object->instances.size()
      || !object->instances[size_t(instanceIndex)]) {
    lastError_ = tr("添加 SVG 失败：实例索引无效");
    return false;
  }
  // All instances share the edited volume, including those on other plates.
  if (m_plateList) {
    for (int i = 0; i < int(object->instances.size()); ++i) {
      const int index = m_plateList->findInstanceBelongs(objectIndex, i);
      const auto *plate = index >= 0 ? m_plateList->plate(index) : nullptr;
      if (plate && (plate->isLocked() || !plate->isPrintable())) {
        lastError_ = tr("当前盘已锁定或不可打印，无法添加 SVG");
        return false;
      }
    }
  }
  if (!std::isfinite(slicerPos.x()) || !std::isfinite(slicerPos.y()) || !std::isfinite(slicerPos.z())
      || !std::isfinite(slicerNormal.x()) || !std::isfinite(slicerNormal.y())
      || !std::isfinite(slicerNormal.z())) {
    lastError_ = tr("添加 SVG 失败：表面落点无效");
    return false;
  }
  Slic3r::Vec3d normal(slicerNormal.x(), slicerNormal.y(), slicerNormal.z());
  const double nLen = normal.norm();
  if (!(nLen > 1e-6)) {
    lastError_ = tr("添加 SVG 失败：表面法线无效");
    return false;
  }
  normal /= nLen;
  const Slic3r::Vec3d position(slicerPos.x(), slicerPos.y(), slicerPos.z());

  // Upstream EmbossJob.cpp:1605-1607, in the hit instance's local frame.
  // Guard normal == +UnitZ where Emboss::create_transformation_onto_surface
  // normalizes a zero cross product.
  const Slic3r::Transform3d surfaceTr = (normal.z() == 1.0)
      ? Slic3r::Transform3d(Eigen::Translation3d(position))
      : Slic3r::Emboss::create_transformation_onto_surface(position, normal);
  const Slic3r::Transform3d volumeTr =
      object->instances[size_t(instanceIndex)]->get_matrix().inverse() * surfaceTr;
  if (!volumeTr.matrix().allFinite()) {
    lastError_ = tr("添加 SVG 失败：实例变换不可逆");
    return false;
  }

  if (!attachSvg(*object, svgFilePath, depthModifier, lastError_, &volumeTr))
    return false;
  emit projectChanged();
  return true;
}

int ProjectService::addSvgObjectAtBedPoint(const QString &path, float depthModifier, const QPointF &bed)
{
  if (loading_ || saving_)
    return -1;
  const bool hasHit = qIsFinite(bed.x()) && qIsFinite(bed.y());
  auto *plate = m_plateList ? m_plateList->currentPlate() : nullptr;
  if (hasHit && m_plateList && m_plateList->plateCount() > 1) {
    const int index = m_plateList->computePlateIndex(bed.x(), bed.y());
    if (index >= 0 && index < m_plateList->plateCount())
      plate = m_plateList->plate(index);
  }
  if (plate && (plate->isLocked() || !plate->isPrintable()))
    return -1;

  Slic3r::Model staged;
  auto *object = staged.add_object();
  object->name = QFileInfo(path).completeBaseName().toStdString();
  object->module_name = "default";
  if (!attachSvg(*object, path, depthModifier, lastError_))
    return -1;
  // Keep the local origin at the geometric centre, as on 3MF restore.
  // The instance offset then remains the drop point after undo/redo.
  object->center_around_origin();
  auto *instance = object->add_instance();
  if (hasHit)
    instance->set_offset(Slic3r::Vec3d(bed.x(), bed.y(), 0.));
  else
    centerInstanceOnCurrentPlate(object, instance);
  object->ensure_on_bed();
  if (!model_)
    model_ = new Slic3r::Model();
  model_->add_object(*object);
  const int index = int(model_->objects.size()) - 1;
  if (plate)
    plate->addInstance(index, 0);
  syncObjectMetadataMirrors();
  emit projectChanged();
  return index;
}

// ── 网格简化（对齐上游 GLGizmoSimplify → its_quadric_edge_collapse）──

bool ProjectService::simplifyObject(int objectIndex, int wantedCount, float maxError)
{
  if (loading_)
  {
    lastError_ = tr("加载中，无法简化");
    emit projectChanged();
    return false;
  }

  if (objectIndex < 0 || objectIndex >= objectNames_.size())
  {
    lastError_ = tr("简化失败：对象索引无效");
    emit projectChanged();
    return false;
  }

  if (!model_ || size_t(objectIndex) >= model_->objects.size() || !model_->objects[size_t(objectIndex)])
  {
    lastError_ = tr("简化失败：模型对象无效");
    emit projectChanged();
    return false;
  }

  auto *obj = model_->objects[size_t(objectIndex)];

  try
  {
    for (auto *vol : obj->volumes)
    {
      if (!vol || vol->mesh().its.vertices.empty())
        continue;

      // Copy its (vol->mesh() returns const ref, need mutable copy)
      auto itsCopy = vol->mesh().its;
      const uint32_t originalCount = uint32_t(itsCopy.indices.size());

      // 对齐上游 GLGizmoSimplify 参数传递
      uint32_t targetCount = (wantedCount > 0) ? uint32_t(wantedCount) : 0;
      float errorVal = (maxError > 0.0f) ? maxError : std::numeric_limits<float>::max();

      Slic3r::its_quadric_edge_collapse(itsCopy, targetCount, &errorVal);

      const uint32_t newCount = uint32_t(itsCopy.indices.size());
      qInfo("[ProjectService] simplifyObject(%d): %u -> %u triangles",
            objectIndex, originalCount, newCount);

      // Replace volume mesh with simplified version (对齐上游 GLGizmoSimplify 结果回写)
      vol->set_mesh(std::move(itsCopy));
    }

    lastError_.clear();
    emit projectChanged();
    return true;
  }
  catch (const std::exception &ex)
  {
    lastError_ = tr("简化失败：%1").arg(QString::fromStdString(ex.what()));
    emit projectChanged();
    return false;
  }
}

// Phase 240 (GIZ-06): preview-only decimation. Runs the same
// its_quadric_edge_collapse as simplifyObject on a COPY and reports the
// resulting facet count without mutating the model (Apply commits through
// simplifyObject; Cancel just drops the count).
int ProjectService::simplifyObjectPreview(int objectIndex, int wantedCount,
                                              float maxError) const
{
  if (!model_ || objectIndex < 0 || size_t(objectIndex) >= model_->objects.size()
      || !model_->objects[size_t(objectIndex)])
    return -1;
  auto *obj = model_->objects[size_t(objectIndex)];
  try
  {
    // Preview counts the whole object's triangles after decimating every
    // volume copy (mirrors simplifyObject's per-volume loop).
    int totalAfter = 0;
    for (const auto *vol : obj->volumes)
    {
      if (!vol || vol->mesh().its.vertices.empty())
        continue;
      auto itsCopy = vol->mesh().its;
      const uint32_t targetCount = (wantedCount > 0) ? uint32_t(wantedCount) : 0;
      float errorVal = (maxError > 0.0f) ? maxError : std::numeric_limits<float>::max();
      Slic3r::its_quadric_edge_collapse(itsCopy, targetCount, &errorVal);
      totalAfter += int(itsCopy.indices.size());
    }
    return totalAfter;
  }
  catch (const std::exception &)
  {
    return -1;
  }
}

bool ProjectService::applySimplifiedMeshes(
    int objectIndex, int volumeIndex,
    const std::shared_ptr<const indexed_triangle_set> &mesh, bool keepPainting)
{
  if (!model_ || !mesh || objectIndex < 0 || size_t(objectIndex) >= model_->objects.size())
    return false;
  auto *obj = model_->objects[size_t(objectIndex)];
  if (!obj || volumeIndex < 0 || size_t(volumeIndex) >= obj->volumes.size())
    return false;
  auto *vol = obj->volumes[size_t(volumeIndex)];
  if (!vol || !vol->is_model_part())
    return false;
  std::optional<Slic3r::TriangleSelector::SavedPainting> saved;
  if (keepPainting)
    saved = vol->save_painting();
  vol->set_mesh(*mesh);
  vol->restore_painting(saved);
  vol->calculate_convex_hull();
  vol->invalidate_convex_hull_2d();
  vol->set_new_unique_id();
  obj->invalidate_bounding_box();
  obj->ensure_on_bed();
  lastError_.clear();
  emit projectChanged();
  return true;
}

std::array<double, 16> ProjectService::volumeLocalMatrix(int objectIndex, int volumeIndex) const
{
  std::array<double, 16> out{1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
  if (!model_ || objectIndex < 0 || size_t(objectIndex) >= model_->objects.size()
      || !model_->objects[size_t(objectIndex)])
    return out;
  auto *obj = model_->objects[size_t(objectIndex)];
  if (volumeIndex < 0 || size_t(volumeIndex) >= obj->volumes.size() || !obj->volumes[size_t(volumeIndex)])
    return out;
  const double *d = obj->volumes[size_t(volumeIndex)]->get_transformation().get_matrix().matrix().data();
  for (size_t k = 0; k < 16; ++k)
    out[k] = d[k];
  return out;
}

QList<int> ProjectService::platesForObjectInstances(int objectIndex) const
{
  QList<int> out;
  if (!m_plateList || objectIndex < 0)
    return out;
  // Outside instances still belong to their plates. Editing or deleting
  // them changes those plates' readiness and previous preview results.
  for (int pi = 0; pi < m_plateList->plateCount(); ++pi) {
    const auto &members = m_plateList->plate(pi)->objToInstanceSet();
    const auto it = members.lower_bound({objectIndex, 0});
    if (it != members.end() && it->first == objectIndex)
      out.append(pi);
  }
  return out;
}

bool ProjectService::restoreVolumeMeshHandle(
    int objectIndex, int volumeIndex, const std::shared_ptr<const Slic3r::TriangleMesh> &mesh)
{
  if (!model_ || !mesh || objectIndex < 0 || size_t(objectIndex) >= model_->objects.size())
    return false;
  auto *obj = model_->objects[size_t(objectIndex)];
  if (!obj || volumeIndex < 0 || size_t(volumeIndex) >= obj->volumes.size())
    return false;
  auto *vol = obj->volumes[size_t(volumeIndex)];
  if (!vol)
    return false;
  { std::shared_ptr<const Slic3r::TriangleMesh> m = mesh; vol->set_mesh(m); }
  vol->calculate_convex_hull();
  vol->invalidate_convex_hull_2d();
  vol->set_new_unique_id();
  obj->invalidate_bounding_box();
  obj->ensure_on_bed();
  lastError_.clear();
  emit projectChanged();
  return true;
}

ProjectService::SimplifyUndoState ProjectService::captureSimplifyUndoState(int objectIndex, int volumeIndex) const
{
  SimplifyUndoState st;
  if (!model_ || objectIndex < 0 || size_t(objectIndex) >= model_->objects.size()
      || !model_->objects[size_t(objectIndex)])
    return st;
  auto *obj = model_->objects[size_t(objectIndex)];
  if (volumeIndex >= 0 && size_t(volumeIndex) < obj->volumes.size() && obj->volumes[size_t(volumeIndex)])
  {
    auto *vol = obj->volumes[size_t(volumeIndex)];
    st.painting = vol->save_painting();
    st.volumeId = quint64(vol->id().id);
  }
  for (const auto *inst : obj->instances)
  {
    if (!inst)
      continue;
    std::array<double, 16> m{};
    const double *d = inst->get_transformation().get_matrix().matrix().data();
    for (size_t k = 0; k < 16; ++k)
      m[k] = d[k];
    st.instanceMatrices.push_back(m);
  }
  return st;
}

bool ProjectService::restoreVolumeMeshHandleExact(
    int objectIndex, int volumeIndex, const std::shared_ptr<const Slic3r::TriangleMesh> &mesh,
    const SimplifyUndoState &state)
{
  if (!model_ || !mesh || objectIndex < 0 || size_t(objectIndex) >= model_->objects.size())
    return false;
  auto *obj = model_->objects[size_t(objectIndex)];
  if (!obj || volumeIndex < 0 || size_t(volumeIndex) >= obj->volumes.size())
    return false;
  auto *vol = obj->volumes[size_t(volumeIndex)];
  if (!vol)
    return false;
  { std::shared_ptr<const Slic3r::TriangleMesh> m = mesh; vol->set_mesh(m); }
  if (state.painting && state.painting->mesh.its.vertices.size() == vol->mesh().its.vertices.size()
      && state.painting->mesh.its.indices == vol->mesh().its.indices)
  {
    // Identical geometry: restore counts verbatim (no spatial remap loss).
    vol->supported_facets.set_data(Slic3r::TriangleSelector::TriangleSplittingData(state.painting->supported));
    vol->seam_facets.set_data(Slic3r::TriangleSelector::TriangleSplittingData(state.painting->seam));
    vol->mmu_segmentation_facets.set_data(Slic3r::TriangleSelector::TriangleSplittingData(state.painting->mmu));
    vol->fuzzy_skin_facets.set_data(Slic3r::TriangleSelector::TriangleSplittingData(state.painting->fuzzy));
  }
  else
    vol->restore_painting(state.painting);
  vol->calculate_convex_hull();
  vol->invalidate_convex_hull_2d();
  vol->set_new_unique_id();
  obj->invalidate_bounding_box();
  // Exact instance poses (no ensure_on_bed re-drop).
  size_t ii = 0;
  for (auto *inst : obj->instances)
  {
    if (!inst || ii >= state.instanceMatrices.size())
      continue;
    Eigen::Matrix<double, 4, 4> mat;
    for (size_t k = 0; k < 16; ++k)
      mat.data()[k] = state.instanceMatrices[ii][k];
    inst->set_transformation(Slic3r::Geometry::Transformation(Slic3r::Transform3d(mat)));
    ++ii;
  }
  lastError_.clear();
  emit projectChanged();
  return true;
}

bool ProjectService::importMultiVolumeCadObject(
    int plateIndex, const QString &displayName,
    const QList<OWzx::CadColorPart> &colorParts,
    const QList<int> &extruderIds1Based, int *outObjectIndex)
{
  if (loading_ || saving_)
  {
    lastError_ = tr("加载或保存中，无法导入多色模型");
    return false;
  }
  if (!m_plateList || plateIndex < 0 || plateIndex >= m_plateList->plateCount()
      || colorParts.isEmpty())
  {
    lastError_ = tr("多色 CAD 导入参数无效");
    return false;
  }

  std::vector<Slic3r::TriangleMesh> loadedMeshes;
  loadedMeshes.reserve(size_t(colorParts.size()));
  Slic3r::BoundingBoxf3 sharedBox;
  try
  {
    for (const OWzx::CadColorPart &part : colorParts)
    {
      if (part.stlPath.isEmpty() || !QFileInfo::exists(part.stlPath))
      {
        lastError_ = tr("多色 CAD 部件 STL 缺失：%1").arg(part.name);
        return false;
      }
      Slic3r::Model partModel;
      if (!Slic3r::load_stl(part.stlPath.toStdString().c_str(), &partModel)
          || partModel.objects.empty()
          || partModel.objects.front()->volumes.empty())
      {
        lastError_ = tr("加载多色 CAD 部件失败：%1").arg(part.name);
        return false;
      }
      Slic3r::TriangleMesh mesh = partModel.objects.front()->raw_mesh();
      if (mesh.empty() || mesh.its.vertices.empty() || mesh.its.indices.empty())
      {
        lastError_ = tr("多色 CAD 部件网格为空：%1").arg(part.name);
        return false;
      }
      sharedBox.merge(mesh.bounding_box());
      loadedMeshes.push_back(std::move(mesh));
    }
  }
  catch (const std::exception &e)
  {
    lastError_ = QString::fromUtf8(e.what());
    return false;
  }

  if (!sharedBox.defined || loadedMeshes.empty())
  {
    lastError_ = tr("多色 CAD 部件无有效几何");
    return false;
  }

  // Single shared centering shift across all color parts so every volume
  // remains locked in exact sub-micron registration inside ONE ModelObject.
  const Slic3r::Vec3f shift(
      float(-0.5 * (sharedBox.min.x() + sharedBox.max.x())),
      float(-0.5 * (sharedBox.min.y() + sharedBox.max.y())),
      float(-sharedBox.min.z()));

  if (!model_)
    model_ = new Slic3r::Model();
  if (m_plateList->plateWidth() <= 0 || m_plateList->plateDepth() <= 0)
    m_plateList->setPlateSize(m_bedWidthMm, m_bedDepthMm, m_plateList->plateHeight());
  m_plateList->setModel(model_);

  auto *obj = model_->add_object();
  if (!obj)
  {
    lastError_ = tr("创建多色 CAD 模型对象失败");
    return false;
  }
  const QString trimmedName = displayName.trimmed();
  obj->name = trimmedName.isEmpty() ? std::string("parametric_part") : trimmedName.toStdString();
  obj->module_name = "default";

  for (int i = 0; i < colorParts.size(); ++i)
  {
    loadedMeshes[size_t(i)].translate(shift.x(), shift.y(), shift.z());
    auto *vol = obj->add_volume(std::move(loadedMeshes[size_t(i)]),
                                Slic3r::ModelVolumeType::MODEL_PART,
                                /*modify_to_center_geometry=*/false);
    if (!vol)
      continue;
    const QString partName = colorParts.at(i).name.trimmed();
    vol->name = partName.isEmpty()
                    ? QStringLiteral("part_%1").arg(i + 1).toStdString()
                    : partName.toStdString();
    const int extId = (i < extruderIds1Based.size()) ? extruderIds1Based.at(i) : (i + 1);
    if (extId > 0)
      vol->config.set_key_value("extruder", new Slic3r::ConfigOptionInt(extId));
    vol->calculate_convex_hull();
    vol->invalidate_convex_hull_2d();
    vol->set_new_unique_id();
  }
  obj->invalidate_bounding_box();

  auto *inst = obj->add_instance();
  const double plateW = m_plateList->plateWidth() > 0 ? m_plateList->plateWidth() : double(m_bedWidthMm);
  const double plateD = m_plateList->plateDepth() > 0 ? m_plateList->plateDepth() : double(m_bedDepthMm);
  double gridOffX = 0.0, gridOffY = 0.0;
  OWzx::PartPlateGridLayout::gridOffset(plateIndex, std::max(1, m_plateList->plateCount()),
                                        plateW, plateD, &gridOffX, &gridOffY);
  Slic3r::Vec2d center(gridOffX + plateW * 0.5, gridOffY + plateD * 0.5);
  if (owzx::isValidPrintableArea(m_plateList->printableAreaPoints()))
  {
    const auto bounds = Slic3r::get_extents(m_plateList->printableAreaPoints());
    if (std::lround(bounds.size().x()) == std::lround(plateW)
        && std::lround(bounds.size().y()) == std::lround(plateD))
    {
      center = bounds.center() + Slic3r::Vec2d(gridOffX, gridOffY);
    }
  }
  inst->set_offset(Slic3r::Vec3d(center.x(), center.y(), 0.0));
  obj->ensure_on_bed();

  const int objectIndex = int(model_->objects.size()) - 1;
  if (auto *targetPlate = m_plateList->plate(plateIndex))
    targetPlate->addInstance(objectIndex, 0);
  syncObjectMetadataMirrors();
  modelCount_ = objectNames_.size();
  if (outObjectIndex)
    *outObjectIndex = objectIndex;
  lastError_.clear();
  emit projectChanged();
  return true;
}

ProjectService::MultiVolumeUndoState ProjectService::captureMultiVolumeUndoState(int objectIndex) const
{
  MultiVolumeUndoState st;
  if (!model_ || objectIndex < 0 || size_t(objectIndex) >= model_->objects.size()
      || !model_->objects[size_t(objectIndex)])
    return st;
  auto *obj = model_->objects[size_t(objectIndex)];
  for (const auto *vol : obj->volumes)
  {
    if (!vol || !vol->is_model_part() || vol->is_text() || vol->is_svg())
      continue;
    MultiVolumePartSnapshot part;
    part.name = QString::fromStdString(vol->name);
    if (const auto *extOpt = static_cast<const Slic3r::ConfigOptionInt *>(
            vol->config.option("extruder")))
      part.extruderId = int(extOpt->getInt());
    part.mesh = vol->mesh_ptr();
    const double *vd = vol->get_transformation().get_matrix().matrix().data();
    for (size_t k = 0; k < 16; ++k)
      part.volumeMatrix[k] = vd[k];
    part.painting = vol->save_painting();
    st.parts.push_back(std::move(part));
  }
  for (const auto *inst : obj->instances)
  {
    if (!inst)
      continue;
    std::array<double, 16> m{};
    const double *d = inst->get_transformation().get_matrix().matrix().data();
    for (size_t k = 0; k < 16; ++k)
      m[k] = d[k];
    st.instanceMatrices.push_back(m);
  }
  return st;
}

bool ProjectService::replaceObjectVolumesExact(
    int objectIndex, const QList<OWzx::CadColorEditPart> &parts,
    const QList<int> &extruderIds1Based, const MultiVolumeUndoState &poseState)
{
  if (!model_ || objectIndex < 0 || size_t(objectIndex) >= model_->objects.size()
      || parts.isEmpty())
    return false;
  auto *obj = model_->objects[size_t(objectIndex)];
  if (!obj)
    return false;

  Slic3r::BoundingBoxf3 sharedBox;
  for (const OWzx::CadColorEditPart &part : parts)
  {
    if (!part.mesh || part.mesh->its.vertices.empty() || part.mesh->its.indices.empty())
      return false;
    sharedBox.merge(part.mesh->bounding_box());
  }
  if (!sharedBox.defined)
    return false;

  const Slic3r::Vec3f shift(
      float(-0.5 * (sharedBox.min.x() + sharedBox.max.x())),
      float(-0.5 * (sharedBox.min.y() + sharedBox.max.y())),
      float(-sharedBox.min.z()));

  std::vector<Slic3r::TriangleMesh> shiftedMeshes;
  shiftedMeshes.reserve(size_t(parts.size()));
  for (const OWzx::CadColorEditPart &part : parts)
  {
    indexed_triangle_set itsCopy = part.mesh->its;
    for (auto &v : itsCopy.vertices)
    {
      v.x() += shift.x();
      v.y() += shift.y();
      v.z() += shift.z();
    }
    shiftedMeshes.emplace_back(std::move(itsCopy));
  }

  std::vector<Slic3r::ModelVolume *> preserved;
  std::vector<Slic3r::ModelVolume *> toDelete;
  for (auto *v : obj->volumes)
  {
    if (!v)
      continue;
    if (v->is_model_part() && !v->is_text() && !v->is_svg())
      toDelete.push_back(v);
    else
      preserved.push_back(v);
  }
  obj->volumes.clear();
  for (auto *v : toDelete)
    delete v;

  for (int i = 0; i < parts.size(); ++i)
  {
    auto *vol = obj->add_volume(std::move(shiftedMeshes[size_t(i)]),
                                Slic3r::ModelVolumeType::MODEL_PART,
                                /*modify_to_center_geometry=*/false);
    if (!vol)
      continue;
    const QString partName = parts.at(i).name.trimmed();
    vol->name = partName.isEmpty()
                    ? QStringLiteral("part_%1").arg(i + 1).toStdString()
                    : partName.toStdString();
    const int extId = (i < extruderIds1Based.size()) ? extruderIds1Based.at(i) : (i + 1);
    if (extId > 0)
      vol->config.set_key_value("extruder", new Slic3r::ConfigOptionInt(extId));
    vol->calculate_convex_hull();
    vol->invalidate_convex_hull_2d();
    vol->set_new_unique_id();
  }
  for (auto *v : preserved)
    obj->volumes.push_back(v);

  obj->invalidate_bounding_box();
  size_t ii = 0;
  for (auto *inst : obj->instances)
  {
    if (!inst || ii >= poseState.instanceMatrices.size())
      continue;
    Eigen::Matrix<double, 4, 4> mat;
    for (size_t k = 0; k < 16; ++k)
      mat.data()[k] = poseState.instanceMatrices[ii][k];
    inst->set_transformation(Slic3r::Geometry::Transformation(Slic3r::Transform3d(mat)));
    ++ii;
  }
  syncObjectMetadataMirrors();
  lastError_.clear();
  emit projectChanged();
  return true;
}

bool ProjectService::restoreMultiVolumeUndoState(int objectIndex,
                                                 const MultiVolumeUndoState &state)
{
  if (!model_ || objectIndex < 0 || size_t(objectIndex) >= model_->objects.size()
      || state.parts.empty())
    return false;
  auto *obj = model_->objects[size_t(objectIndex)];
  if (!obj)
    return false;
  for (const MultiVolumePartSnapshot &part : state.parts)
  {
    if (!part.mesh)
      return false;
  }

  std::vector<Slic3r::ModelVolume *> preserved;
  std::vector<Slic3r::ModelVolume *> toDelete;
  for (auto *v : obj->volumes)
  {
    if (!v)
      continue;
    if (v->is_model_part() && !v->is_text() && !v->is_svg())
      toDelete.push_back(v);
    else
      preserved.push_back(v);
  }
  obj->volumes.clear();
  for (auto *v : toDelete)
    delete v;

  for (const MultiVolumePartSnapshot &part : state.parts)
  {
    auto *vol = obj->add_volume(Slic3r::TriangleMesh(),
                                Slic3r::ModelVolumeType::MODEL_PART,
                                /*modify_to_center_geometry=*/false);
    if (!vol)
      continue;
    {
      std::shared_ptr<const Slic3r::TriangleMesh> m = part.mesh;
      vol->set_mesh(m);
    }
    vol->name = part.name.toStdString();
    if (part.extruderId > 0)
      vol->config.set_key_value("extruder", new Slic3r::ConfigOptionInt(part.extruderId));
    Eigen::Matrix<double, 4, 4> vmat;
    for (size_t k = 0; k < 16; ++k)
      vmat.data()[k] = part.volumeMatrix[k];
    vol->set_transformation(Slic3r::Geometry::Transformation(Slic3r::Transform3d(vmat)));
    if (part.painting && part.painting->mesh.its.vertices.size() == vol->mesh().its.vertices.size()
        && part.painting->mesh.its.indices == vol->mesh().its.indices)
    {
      vol->supported_facets.set_data(Slic3r::TriangleSelector::TriangleSplittingData(part.painting->supported));
      vol->seam_facets.set_data(Slic3r::TriangleSelector::TriangleSplittingData(part.painting->seam));
      vol->mmu_segmentation_facets.set_data(Slic3r::TriangleSelector::TriangleSplittingData(part.painting->mmu));
      vol->fuzzy_skin_facets.set_data(Slic3r::TriangleSelector::TriangleSplittingData(part.painting->fuzzy));
    }
    else if (part.painting)
    {
      vol->restore_painting(part.painting);
    }
    vol->calculate_convex_hull();
    vol->invalidate_convex_hull_2d();
    vol->set_new_unique_id();
  }
  for (auto *v : preserved)
    obj->volumes.push_back(v);

  obj->invalidate_bounding_box();
  size_t ii = 0;
  for (auto *inst : obj->instances)
  {
    if (!inst || ii >= state.instanceMatrices.size())
      continue;
    Eigen::Matrix<double, 4, 4> mat;
    for (size_t k = 0; k < 16; ++k)
      mat.data()[k] = state.instanceMatrices[ii][k];
    inst->set_transformation(Slic3r::Geometry::Transformation(Slic3r::Transform3d(mat)));
    ++ii;
  }
  syncObjectMetadataMirrors();
  lastError_.clear();
  emit projectChanged();
  return true;
}

quint64 ProjectService::objectStableId(int objectIndex) const
{
  if (!model_ || objectIndex < 0 || size_t(objectIndex) >= model_->objects.size()
      || !model_->objects[size_t(objectIndex)])
    return 0;
  return quint64(model_->objects[size_t(objectIndex)]->id().id);
}

quint64 ProjectService::volumeStableId(int objectIndex, int volumeIndex) const
{
  if (!model_ || objectIndex < 0 || size_t(objectIndex) >= model_->objects.size()
      || !model_->objects[size_t(objectIndex)])
    return 0;
  auto *obj = model_->objects[size_t(objectIndex)];
  if (volumeIndex < 0 || size_t(volumeIndex) >= obj->volumes.size() || !obj->volumes[size_t(volumeIndex)])
    return 0;
  return quint64(obj->volumes[size_t(volumeIndex)]->id().id);
}

const void *ProjectService::volumeSourceMeshPtr(int objectIndex, int volumeIndex) const
{
  if (!model_ || objectIndex < 0 || size_t(objectIndex) >= model_->objects.size()
      || !model_->objects[size_t(objectIndex)])
    return nullptr;
  auto *obj = model_->objects[size_t(objectIndex)];
  if (volumeIndex < 0 || size_t(volumeIndex) >= obj->volumes.size() || !obj->volumes[size_t(volumeIndex)])
    return nullptr;
  return static_cast<const void *>(obj->volumes[size_t(volumeIndex)]->mesh_ptr().get());
}

// Phase 240 (GIZ-06): read a volume's TextConfiguration (upstream
// ModelVolume::text_configuration, Model.hpp:876) back for in-place editing.
QVariantMap ProjectService::volumeTextConfiguration(int objectIndex,
                                                        int volumeIndex) const
{
  QVariantMap out;
  out.insert(QStringLiteral("valid"), false);
  if (!model_ || objectIndex < 0 || size_t(objectIndex) >= model_->objects.size()
      || !model_->objects[size_t(objectIndex)])
    return out;
  const auto *obj = model_->objects[size_t(objectIndex)];
  if (volumeIndex < 0 || size_t(volumeIndex) >= obj->volumes.size())
    return out;
  const Slic3r::ModelVolume *vol = obj->volumes[size_t(volumeIndex)];
  if (!vol || !vol->text_configuration.has_value())
    return out;

  const Slic3r::TextConfiguration &cfg = *vol->text_configuration;
  out.insert(QStringLiteral("valid"), true);
  out.insert(QStringLiteral("text"), QString::fromStdString(cfg.text));
  out.insert(QStringLiteral("fontPath"), QString::fromStdString(cfg.style.path));
  out.insert(QStringLiteral("height"), double(cfg.style.prop.size_in_mm));
  // Depth is a projection property upstream (round-trips via the mesh Z
  // extent); report the current emboss-depth state as the best available
  // approximation.
  out.insert(QStringLiteral("depth"), double(m_embossDepth));
  out.insert(QStringLiteral("boldness"),
             double(cfg.style.prop.boldness.value_or(0.f)));
  // Upstream skew (italic, optional<float>) maps back to a boolean
  // (absent/0 = off).
  out.insert(QStringLiteral("italic"),
             cfg.style.prop.skew.has_value() && std::abs(*cfg.style.prop.skew) > 1e-6f);
  return out;
}

// Phase 240 (GIZ-06): re-generate an existing text volume's mesh in place
// (upstream GLGizmoEmboss in-place editing). Same text2shapes + polygons2model
// pipeline as performEmbossVolumeAdd, but the resulting mesh REPLACES the
// target volume's mesh instead of appending a new volume.
bool ProjectService::updateTextVolume(int objectIndex, int volumeIndex,
                                          const QString &text)
{
  if (!model_ || objectIndex < 0 || size_t(objectIndex) >= model_->objects.size()
      || !model_->objects[size_t(objectIndex)])
  {
    lastError_ = tr("Text volume update failed: invalid object index");
    return false;
  }
  Slic3r::ModelObject *obj = model_->objects[size_t(objectIndex)];
  if (volumeIndex < 0 || size_t(volumeIndex) >= obj->volumes.size())
  {
    lastError_ = tr("Text volume update failed: invalid volume index");
    return false;
  }
  Slic3r::ModelVolume *vol = obj->volumes[size_t(volumeIndex)];
  if (!vol)
  {
    lastError_ = tr("Text volume update failed: null volume");
    return false;
  }
  if (text.isEmpty())
  {
    lastError_ = tr("Text volume update failed: empty text");
    return false;
  }
  try
  {
    const std::string fontPath = m_embossFontPath.empty()
        ? defaultEmbossFontPath()
        : m_embossFontPath;
    auto font_file = Slic3r::Emboss::create_font_file(fontPath.c_str());
    if (!font_file)
    {
      lastError_ = tr("Text volume update failed: cannot load font");
      return false;
    }
    Slic3r::Emboss::FontFileWithCache font_cache(std::move(font_file));

    Slic3r::FontProp font_prop;
    font_prop.size_in_mm = static_cast<double>(m_embossHeight > 0.0f ? m_embossHeight : 10.0f);
    font_prop.boldness = m_embossBoldness;
    if (m_embossItalic)
      font_prop.skew = 0.4;

    auto shapes = Slic3r::Emboss::text2shapes(font_cache,
                                              text.toUtf8().constData(),
                                              font_prop);
    if (shapes.expolygons.empty())
    {
      lastError_ = tr("Text volume update failed: font rendering returned empty result");
      return false;
    }
    const double depth = static_cast<double>(m_embossDepth > 0.0f ? m_embossDepth : 2.0);
    auto its = embossTextMesh(shapes.expolygons, font_prop, font_cache, depth);
    if (its.vertices.empty())
    {
      lastError_ = tr("Text volume update failed: mesh generation failed");
      return false;
    }

    // In-place mesh replacement (upstream keeps the volume identity).
    vol->set_mesh(std::move(its));
    const QString volName = text.length() > 12 ? text.left(12) + "..." : text;
    vol->name = volName.toStdString();
    attachEmbossMetadata(vol, text, fontPath, m_embossHeight, m_embossDepth,
                         m_embossBoldness, m_embossItalic);
    obj->invalidate_bounding_box();

    lastError_.clear();
    emit projectChanged();
    return true;
  }
  catch (const std::exception &e)
  {
    lastError_ = QString::fromUtf8(e.what());
    return false;
  }
}
