#include "core/viewmodels/Vibe3DViewModel.h"
#include "core/ai/AiCliAdapter.h"
#include "core/services/CadParametricService.h"
#include "core/services/CadQuadViewRenderer.h"
#include "core/services/ProjectService.h"
#include "core/services/VibeMeshRepair.h"
#include "core/services/SliceService.h"
#include "core/viewmodels/EditorViewModel.h"

#include <QtConcurrent/QtConcurrentRun>
#include <QFutureWatcher>
#include <libslic3r/TriangleMesh.hpp>
#include <cmath>
#include <QFileInfo>

namespace OWzx {
Vibe3DViewModel::Vibe3DViewModel(ProjectService *p, EditorViewModel *e, SliceService *s,
                               CadParametricService *cad, QObject *parent)
    : QObject(parent), project_(p), editor_(e), slice_(s), cad_(cad),
      runtime_(new NativeAiAgentRuntime(nullptr, this))
{
  // Whole draft changes also replace depths. Slider edits notify only depth bindings.
  connect(this, &Vibe3DViewModel::changed, this, &Vibe3DViewModel::poseDepthsChanged);
  connect(this, &Vibe3DViewModel::changed, this, &Vibe3DViewModel::surfaceFrameChanged);
  connect(this, &Vibe3DViewModel::changed, this, &Vibe3DViewModel::viewCountChanged);
  // This isolated conversation has no app tools. Only a candidate STL can
  // cross the boundary, via the existing OS-restricted Three.js runner.
  connect(runtime_, &NativeAiAgentRuntime::assistantTextChanged, this,
          [this](const QString &text) { response_ = text; });
  connect(runtime_, &NativeAiAgentRuntime::turnFinished, this, [this](bool error) {
    if (!busy_) return;
    if (error || response_.isEmpty())
      fail(tr("生成失败，请检查模型配置后重试。"));
    else if (reviewing_)
      finishReview();
    else
      build();
  });
  auto invalidate = [this] {
    if (sourceObject_ >= 0 && (!editableSelection() || (index_ >= 0 && !target_.current(project_, editor_)))) {
      close();
      fail(tr("目标已变化，请重新打开 Vibe 3D。"));
    }
  };
  connect(p, &ProjectService::projectChanged, this, invalidate);
  connect(e, &EditorViewModel::selectionChanged, this, invalidate);
  connect(p, &ProjectService::loadingChanged, this, invalidate);
  connect(e, &EditorViewModel::busyStateChanged, this, invalidate);
  connect(s, &SliceService::slicingChanged, this, invalidate);
  connect(s, &SliceService::sliceAdopted, this, invalidate);
}

void Vibe3DViewModel::configure(NativeAiAgentRuntime::Config cfg)
{
  if (cfg.apiKey == config_.apiKey && cfg.baseUrl == config_.baseUrl && cfg.model == config_.model &&
      cfg.protocol == config_.protocol && cfg.localOllama == config_.localOllama && !config_.systemPrompt.isEmpty()) return;
  if (busy_) cancel();
  emit configurationChanged();
  cfg.systemPrompt = QStringLiteral(
      "You design a single replacement part. Output only JSON with keys name and script. "
      "name is a concise part name. script is JavaScript for an isolated Three.js + Manifold3D "
      "sandbox with THREE and Math injected. No imports, modules, I/O or external libraries. "
      "Start with const Y_UP = false; const PARAMS = {}; const RESULT = new THREE.Group(); "
      "Add closed THREE.Mesh solids to RESULT with at least 1mm overlap at each joint. "
      "They are unioned automatically. Make a detailed printable sculpt, at least 1.2mm thick. "
      "Use compact helper functions and loops for repeating details. Prefer watertight primitives, "
      "overlap adjacent solids and never leave floating decoration. "
      "Z up, -Y front. Use the target local XYZ size in mm for scale. "
      "Include a joining stem if appropriate. "
      "Do not make the rest of the model, stand, or other objects.");
  maxReasoning_ = false;
  config_ = cfg;
  runtime_->configure(cfg);
  const bool codex = cfg.protocol == AiApiProtocol::CliCodex;
  model_ = (codex || !isCliProtocol(cfg.protocol)) && runtime_->configured() && !cfg.model.trimmed().isEmpty()
      ? cfg.model : QString();
  emit changed();
}

bool Vibe3DViewModel::supportsMax() const
{
  return config_.protocol == AiApiProtocol::CliCodex && model_ == QLatin1String("gpt-6.3-astra");
}

QString Vibe3DViewModel::model() const
{
  if (model_.isEmpty() || config_.protocol != AiApiProtocol::CliCodex) return model_;
  return model_ + (maxReasoning_ ? QStringLiteral(" · Max") : QStringLiteral(" · High"));
}

void Vibe3DViewModel::setMaxReasoning(bool enabled)
{
  if (busy_ || !supportsMax() || enabled == maxReasoning_) return;
  maxReasoning_ = enabled;
  emit changed();
}

PartTarget Vibe3DViewModel::editTarget() const
{
  auto copy = target_;
  if (editMesh_) copy.selected.mesh = editMesh_;
  return copy;
}

bool Vibe3DViewModel::requireSurface()
{
  if (editMesh_) return true;
  if (!focusImages_.isEmpty()) fail(tr("此网格无法安全地局部编辑，请先修复模型。"));
  return false;
}

void Vibe3DViewModel::ensureOrbitPngEncoded() const
{
  if (focusImages_.size() > 4 && !focusImages_.at(4).isNull()
      && (focusViews_.size() < 5 || focusViews_.at(4).isEmpty())) {
    if (focusViews_.size() < 5) focusViews_.resize(5);
    focusViews_[4] = encodePngDataUrl(focusImages_.at(4));
  }
}

QStringList Vibe3DViewModel::focusViews() const
{
  ensureOrbitPngEncoded();
  return focusViews_;
}

QImage Vibe3DViewModel::surfaceImage(int view) const
{
  return view >= 0 && view < focusImages_.size() ? focusImages_.at(view) : QImage();
}

void Vibe3DViewModel::setOrbiting(bool active)
{
  if (orbiting_ == active) return;
  orbiting_ = active;
  emit orbitingChanged();
}

void Vibe3DViewModel::open()
{
  close();
  beginEditor();
}

bool Vibe3DViewModel::openFromChat(const QString &mode, const QString &prompt)
{
  if (sessionOpen_ || busy_) return false;
  close();
  chatMode_ = mode;
  chatPrompt_ = prompt;
  beginEditor();
  if (names_.isEmpty()) { close(); return false; }
  return true;
}

void Vibe3DViewModel::beginEditor()
{
  const int obj = editor_->selectedSourceObjectIndex();
  sourceObject_ = obj;
  sourceVolume_ = editor_->selectedVolumeIndex();
  sourceId_ = obj < 0 ? 0 : project_->objectStableId(obj);
  if (editableSelection()) {
    for (int v = 0; v < project_->objectVolumeCount(obj); ++v) {
      if (!editablePart(project_, obj, v)) continue;
      volumes_ << v;
      names_ << QStringLiteral("%1 · %2").arg(v + 1).arg(project_->objectVolumeName(obj, v));
    }
  }
  if (names_.isEmpty())
    fail(tr("请选择未涂装的普通实体。"));
  else
    select(volumes_.size() == 1 ? 0 : int(volumes_.indexOf(editor_->selectedVolumeIndex())));
  if (names_.isEmpty() && !chatMode_.isEmpty()) return;
  sessionOpen_ = true;
  emit requested();
}

void Vibe3DViewModel::select(int i)
{
  review_.reset();
  cancel();
  drafts_.clear();
  serial_ = 0;
  orbitGoal_ = {};
  ++orbitTicket_;
  setOrbiting(false);
  editMesh_.reset();
  focusViews_.clear();
  focusImages_.clear();
  orbitScene_.reset();
  contact_ = {};
  resetGuidance();
  maps_.clear();
  selection_.reset();
  index_ = editableSelection() && i >= 0 && i < volumes_.size() ? i : -1;
  target_ = index_ < 0 ? PartTarget{} :
      capturePart(project_, editor_->selectedSourceObjectIndex(), volumes_[i]);
  if (target_.selected.mesh) {
    selection_ = std::make_shared<Selection>();
    const std::weak_ptr<Selection> ticket = selection_;
    struct Focus {
      PartMesh mesh;
      QStringList images;
      QVector<QImage> viewImages;
      std::shared_ptr<const OrbitScene> orbitScene;
      Contact contact;
      QVector<SurfaceView> maps;
    };
    auto *watch = new QFutureWatcher<Focus>(this);
    connect(watch, &QFutureWatcher<Focus>::finished, this, [this, watch, ticket] {
      watch->deleteLater();
      if (ticket.expired() || !current()) return;
      auto result = watch->result();
      editMesh_ = result.mesh;
      focusViews_ = std::move(result.images);
      focusImages_ = std::move(result.viewImages);
      orbitScene_ = std::move(result.orbitScene);
      contact_ = result.contact;
      maps_ = std::move(result.maps);
      emit changed();
    });
    watch->setFuture(QtConcurrent::run([target = target_,ticket]() mutable {
      Focus focus;
      if (ticket.expired()) return focus;
      focus.contact = partContact(target);
      if (ticket.expired()) return focus;
      focus.mesh = prepareEditMesh(target.selected.mesh);
      if (ticket.expired()) return focus;
      if (focus.mesh) target.selected.mesh = focus.mesh;
      focus.images = previewTarget(target, &focus.maps, &focus.viewImages, &focus.orbitScene);
      return focus;
    }));
  }
  emit changed();
}

void Vibe3DViewModel::lasso(int view, const QVariantList &points)
{
  if (busy_ || orbiting_ || ready() || !current() || view < 0 || view >= maps_.size()) return;
  if (!requireSurface()) return;
  QPolygonF poly;
  for (const auto &p : points) poly << p.toPointF();
  resetGuidance();
  mask_ = pickSurface(maps_[view], view, poly);
  error_ = mask_.faceCount ? QString() : tr("没有选中可见表面。");
  emit changed();
}

void Vibe3DViewModel::clearMask()
{
  if (busy_ || ready()) return;
  resetGuidance();
  error_.clear();
  emit changed();
}

Vibe3DViewModel::~Vibe3DViewModel()
{
  if (cancelToken_) cancelToken_->store(true);
}

void Vibe3DViewModel::cancel()
{
  if (cancelToken_) cancelToken_->store(true);
  ++generation_;
  busy_ = false;
  runtime_->stop();
  runtime_->resetConversation();
  response_.clear();
  if (review_) endReview();
  else active_ = -1;
  pending_ = {};
  reviewing_ = false;
  error_.clear();
  emit changed();
}

void Vibe3DViewModel::close()
{
  sessionOpen_ = false;
  chatMode_.clear();
  chatPrompt_.clear();
  review_.reset();
  drafts_.clear();
  ++orbitTicket_;
  setOrbiting(false);
  sourceObject_ = -1;
  selection_.reset();
  editMesh_.reset();
  focusViews_.clear();
  focusImages_.clear();
  orbitScene_.reset();
  contact_ = {};
  resetGuidance();
  maps_.clear();
  index_ = -1;
  target_ = {};
  names_.clear();
  volumes_.clear();
  cancel();
}

bool Vibe3DViewModel::editableSelection() const
{
  return sourceObject_ >= 0 && !slice_->blocksEditing() && !project_->loading()
      && !editor_->importing() && !editor_->arranging() && !editor_->exporting()
      && editor_->selectedObjectCount() == 1 && editor_->selectedSourceObjectIndex() == sourceObject_
      && editor_->selectedVolumeIndex() == sourceVolume_
      && project_->objectStableId(sourceObject_) == sourceId_ && !cad_->recordForObject(sourceObject_);
}

bool Vibe3DViewModel::current() const
{
  return editableSelection() && target_.current(project_, editor_);
}

void Vibe3DViewModel::fail(const QString &error)
{
  if (review_) endReview();
  busy_ = false;
  reviewing_ = false;
  pending_ = {};
  error_ = error;
  emit changed();
}

void Vibe3DViewModel::runPreview(std::function<PartPreview()> worker)
{
  auto *watch = new QFutureWatcher<PartPreview>(this);
  connect(watch, &QFutureWatcher<PartPreview>::finished, this, [this, watch, ticket = generation_] {
    watch->deleteLater();
    if (ticket != generation_) return;
    if (!current()) {
      fail(tr("目标已变化，请重新打开 Vibe 3D。"));
      return;
    }
    auto r = watch->result();
    if (!r.replacement || r.images.size() != 8) {
      fail(r.error.isEmpty() ? tr("无法预览此部件。") : r.error);
      return;
    }
    pending_.preview = std::move(r);
    pending_.serial = ++serial_;
    pose_ = pending_.pose;
    drafts_.append(std::move(pending_));
    pending_ = {};
    trimHistory();
    active_ = drafts_.size()-1;
    if (review_) {
      continueReview();
      return;
    }
    busy_ = false;
    emit changed();
  });
  watch->setFuture(QtConcurrent::run(std::move(worker)));
}

void Vibe3DViewModel::trimHistory()
{
  // Bound both the count and retained triangle data, even on dense meshes.
  constexpr quint64 budget = 192 * 1024 * 1024;
  quint64 bytes = 0;
  for (int i = drafts_.size()-1; i>=0; --i) {
    const auto &mesh = drafts_.at(i).preview.replacement->its;
    bytes += (mesh.vertices.size() + mesh.indices.size()) * 12;
    if (i < drafts_.size()-1 && (bytes > budget || drafts_.size()-i > 6)) {
      drafts_.remove(0, i+1);
      break;
    }
  }
}

QString Vibe3DViewModel::image(int view, bool after) const
{
  return currentDraft().preview.images.value(view + (after ? 4 : 0));
}

bool Vibe3DViewModel::apply()
{
  if (busy_ || !current() || !ready()) return false;
  // The command synchronously emits projectChanged, so detach the draft first.
  auto target = target_;
  auto preview = currentDraft().preview;
  close();
  if (commitPart(project_, editor_, target, preview)) return true;
  fail(tr("目标已变化，请重新打开 Vibe 3D。"));
  return false;
}
}

namespace OWzx {
QStringList Vibe3DViewModel::history() const
{
  QStringList names;
  for (const auto &draft : drafts_)
    names << QStringLiteral("%1 · %2").arg(draft.serial).arg(draft.preview.name);
  return names;
}

void Vibe3DViewModel::recall(int index)
{
  if (busy_ || !current() || index < 0 || index >= drafts_.size()) return;
  cancelOrbit();
  active_ = index;
  const auto &draft = drafts_.at(index);
  mask_ = draft.mask;
  semantic_ = draft.semantic;
  pose_ = draft.pose;
  if (mask_.view == 4 || pose_.view == 4) {
    maps_.resize(5);
    focusViews_.resize(5);
    focusImages_.resize(5);
    orbitGoal_ = draft.orbitAngles;
    maps_[4] = draft.orbitMap;
    focusViews_[4] = draft.orbitImage;
    focusImages_[4] = draft.orbitFrame;
  }
  error_.clear();
  emit changed();
}

void Vibe3DViewModel::cancelOrbit()
{
  ++orbitTicket_;
  setOrbiting(false);
}

void Vibe3DViewModel::orbit(double yaw, double pitch)
{
  if (!std::isfinite(yaw) || !std::isfinite(pitch) || !current() ||
      maps_.size() < 4 || !orbitScene_ || busy_ || ready()) return;
  orbitGoal_ = QPointF(std::remainder(yaw, 360.), std::clamp(pitch, -85., 85.));
  if (orbiting_) return;
  const bool hadGuidance = mask_.faceCount > 0 || mask_.view >= 0 || semantic_
                           || !pose_.pins.isEmpty() || !error_.isEmpty();
  resetGuidance();
  error_.clear();
  setOrbiting(true);
  nextOrbit();
  if (hadGuidance) emit changed();
}

void Vibe3DViewModel::nextOrbit()
{
  // Only one rasterisation per target can be in flight. Coalesce mouse moves
  // into the latest requested camera, keeping pixels and pick data together.
  struct OrbitFrame { QImage image; SurfaceView map; };
  const std::weak_ptr<Selection> ticket = selection_;
  const quint64 orbitTicket = orbitTicket_;
  const auto scene = orbitScene_;
  if (!scene) {
    setOrbiting(false);
    return;
  }
  auto *watch = new QFutureWatcher<OrbitFrame>(this);
  connect(watch, &QFutureWatcher<OrbitFrame>::finished, this,
          [this, watch, ticket, orbitTicket, goal = orbitGoal_] {
    watch->deleteLater();
    if (ticket.expired() || orbitTicket != orbitTicket_) return;
    if (!current()) {
      setOrbiting(false);
      return;
    }
    auto frame = watch->result();
    if (frame.image.isNull()) {
      setOrbiting(false);
      fail(tr("无法预览此部件。"));
      return;
    }
    const bool grew = focusImages_.size() < 5;
    maps_.resize(5);
    focusImages_.resize(5);
    focusViews_.resize(5);
    maps_[4] = std::move(frame.map);
    focusImages_[4] = std::move(frame.image);
    focusViews_[4].clear();
    if (grew) emit viewCountChanged();
    emit surfaceFrameChanged();
    if (goal != orbitGoal_) {
      nextOrbit();
      return;
    }
    setOrbiting(false);
    // Pre-encode the settled orbit frame off the UI thread so focusViews()
    // is ready without stalling the GUI thread.
    const QImage settledImage = focusImages_.at(4);
    auto *encWatch = new QFutureWatcher<QString>(this);
    connect(encWatch, &QFutureWatcher<QString>::finished, this,
            [this, encWatch, ticket, orbitTicket] {
      encWatch->deleteLater();
      if (ticket.expired() || orbitTicket != orbitTicket_) return;
      const QString encoded = encWatch->result();
      if (!encoded.isEmpty() && focusViews_.size() == 5 && focusViews_.at(4).isEmpty())
        focusViews_[4] = encoded;
    });
    encWatch->setFuture(QtConcurrent::run([settledImage] {
      return encodePngDataUrl(settledImage);
    }));
  });
  watch->setFuture(QtConcurrent::run([scene, ticket, goal = orbitGoal_] {
    OrbitFrame frame;
    if (ticket.expired()) return frame;
    frame.image = orbitSceneImage(*scene, goal.x(), goal.y(), frame.map);
    return frame;
  }));
}
}
