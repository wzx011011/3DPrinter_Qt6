#include "core/viewmodels/Vibe3DViewModel.h"
#include "core/ai/AiCliAdapter.h"
#include "core/services/CadParametricService.h"
#include "core/services/ProjectService.h"
#include "core/services/SliceService.h"
#include "core/viewmodels/EditorViewModel.h"

#include <QtConcurrent/QtConcurrentRun>
#include <QFutureWatcher>
#include <QJsonDocument>
#include <QFileInfo>

namespace OWzx {
Vibe3DViewModel::Vibe3DViewModel(ProjectService *p, EditorViewModel *e, SliceService *s,
                               CadParametricService *cad, QObject *parent)
    : QObject(parent), project_(p), editor_(e), slice_(s), cad_(cad),
      runtime_(new NativeAiAgentRuntime(nullptr, this))
{
  // This isolated conversation has no app tools. Only a candidate STL can
  // cross the boundary, via the existing OS-restricted Three.js runner.
  connect(runtime_, &NativeAiAgentRuntime::assistantTextChanged, this,
          [this](const QString &text) { response_ = text; });
  connect(runtime_, &NativeAiAgentRuntime::turnFinished, this, [this](bool error) {
    if (!busy_) return;
    if (error || response_.isEmpty())
      fail(tr("生成失败，请检查模型配置后重试。"));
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
}

void Vibe3DViewModel::configure(NativeAiAgentRuntime::Config cfg)
{
  if (busy_ && runtime_->busy()) cancel();
  cfg.systemPrompt = QStringLiteral(
      "You design a single replacement part. Output only JSON with keys name and script. "
      "name is a concise part name. script is JavaScript for an isolated Three.js + Manifold3D "
      "sandbox with THREE and Math injected. No imports, modules, I/O or external libraries. "
      "Start with const Y_UP = false; const PARAMS = {}; const RESULT = new THREE.Group(); "
      "Add closed THREE.Mesh solids to RESULT with at least 1mm overlap at each joint. "
      "They are unioned automatically. Make a detailed printable sculpt, at least 1.2mm thick. "
      "Z up, -Y front. Use the target local XYZ size in mm for scale. The new bounding box "
      "will be positioned by the app. Include a joining stem if appropriate. "
      "Do not make the rest of the model, stand, or other objects.");
  config_ = cfg;
  runtime_->configure(cfg);
  model_ = !isCliProtocol(cfg.protocol) && runtime_->configured()
      ? cfg.model : QString();
  emit changed();
}

void Vibe3DViewModel::open()
{
  close();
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
  emit requested();
}

void Vibe3DViewModel::select(int i)
{
  cancel();
  focusViews_.clear();
  contact_ = {};
  mask_ = {};
  maps_.clear();
  ++selectionTicket_;
  index_ = editableSelection() && i >= 0 && i < volumes_.size() ? i : -1;
  target_ = index_ < 0 ? PartTarget{} :
      capturePart(project_, editor_->selectedSourceObjectIndex(), volumes_[i]);
  if (target_.selected.mesh) {
    struct Focus { QStringList images; Contact contact; QVector<SurfaceView> maps; };
    auto *watch = new QFutureWatcher<Focus>(this);
    connect(watch, &QFutureWatcher<Focus>::finished, this, [this, watch, ticket = selectionTicket_] {
      watch->deleteLater();
      if (ticket != selectionTicket_ || !current()) return;
      auto result = watch->result();
      focusViews_ = result.images;
      contact_ = result.contact;
      maps_ = result.maps;
      emit changed();
    });
    watch->setFuture(QtConcurrent::run([target = target_] { Focus focus;
      focus.images = previewTarget(target, &focus.maps);
      focus.contact = partContact(target);
      return focus; }));
  }
  emit changed();
}

void Vibe3DViewModel::lasso(int view, const QVariantList &points)
{
  if (busy_ || ready() || !current() || view < 0 || view >= maps_.size()) return;
  QPolygonF poly;
  for (const auto &p : points) poly << p.toPointF();
  mask_ = pickSurface(maps_[view], view, poly);
  error_ = mask_.faceCount ? QString() : tr("没有选中可见表面。");
  emit changed();
}

void Vibe3DViewModel::clearMask()
{
  if (busy_) return;
  mask_ = {};
  error_.clear();
  emit changed();
}

void Vibe3DViewModel::cancel()
{
  ++generation_;
  busy_ = false;
  runtime_->stop();
  runtime_->resetConversation();
  response_.clear();
  preview_ = {};
  error_.clear();
  emit changed();
}

void Vibe3DViewModel::close()
{
  sourceObject_ = -1;
  ++selectionTicket_;
  focusViews_.clear();
  contact_ = {};
  mask_ = {};
  maps_.clear();
  index_ = -1;
  target_ = {};
  names_.clear();
  volumes_.clear();
  cancel();
}

bool Vibe3DViewModel::editableSelection() const
{
  return sourceObject_ >= 0 && !slice_->slicing() && !project_->loading()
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
  busy_ = false;
  preview_ = {};
  error_ = error;
  emit changed();
}

void Vibe3DViewModel::generate(const QString &description, int fit)
{
  if ((!canReplace() && !selectedFaces()) || busy_ || model_.isEmpty() || !current() || description.trimmed().isEmpty()) return;
  cancel();
  busy_ = true;
  emit changed();
  sculptRequest_ = selectedFaces() > 0;
  auto cfg = config_;
  if (sculptRequest_) {
    cfg.systemPrompt = QStringLiteral(
        "Interpret a local brush stroke. Only these operations are supported: raise (toward camera), "
        "dent (away), up and down (screen vertical). Reply ONLY with JSON {\"operation\":\"raise\","
        "\"mm\":1.0}. Use a positive distance from 0.1 to 10 mm. For unsupported edits return {}.");
  }
  runtime_->configure(cfg);
  generationFit_ = fit == int(Fit::Grip) ? Fit::Grip : Fit::Center;
  auto text = QStringLiteral("XYZ: %1\n%2").arg(size(), description.trimmed());
  if (!sculptRequest_ && generationFit_ == Fit::Grip && hasContact()) {
    text += QStringLiteral("\nGrip at local XYZ mm (%1,%2,%3). Keep a distinct narrow stem on this end, oriented toward the grip. The app translates the grip onto the joint.")
                .arg(contact_.point[0]).arg(contact_.point[1]).arg(contact_.point[2]);
  }
  if (!runtime_->sendMessage(text))
    fail(tr("生成失败，请检查模型配置后重试。"));
}

void Vibe3DViewModel::build()
{
  QString payload = response_.trimmed();
  if (payload.startsWith(QStringLiteral("```")) && payload.endsWith(QStringLiteral("```")))
    payload = payload.section(QLatin1Char('\n'), 1, -2);
  const auto data = QJsonDocument::fromJson(payload.toUtf8()).object();
  if (sculptRequest_) {
    const QStringList tools{QStringLiteral("raise"),QStringLiteral("dent"),
                            QStringLiteral("up"),QStringLiteral("down")};
    const int mode = int(tools.indexOf(data.value(QStringLiteral("operation")).toString()));
    const double mm = data.value(QStringLiteral("mm")).toDouble();
    if (!current() || !selectedFaces() || mode < 0 || !(mm >= .1 && mm <= 10.)) {
      fail(tr("模型未返回有效的部件设计，请调整描述后重试。"));
      return;
    }
    busy_ = false;
    sculpt(mode, mm);
    return;
  }
  const QString name = data.value(QStringLiteral("name")).toString().simplified().left(80);
  const QString script = data.value(QStringLiteral("script")).toString();
  if (!current() || name.isEmpty() || script.trimmed().isEmpty() || script.size() > 131072) {
    fail(tr("模型未返回有效的部件设计，请调整描述后重试。"));
    return;
  }
  cad_->executeScriptAsync(script, name, {}, 0.005, 0.1, false, QStringLiteral("threejs"),
    [guard = QPointer<Vibe3DViewModel>(this), ticket = generation_, name](const CadBuildResult &r) {
      if (!guard || ticket != guard->generation_) return;
      if (!r.ok || !guard->current()) {
        guard->fail(r.error.isEmpty() ? tr("生成失败，请检查模型配置后重试。") : r.error);
        return;
      }
      guard->render(r.stlPath, name, guard->generationFit_);
    });
}

void Vibe3DViewModel::load(const QUrl &file, int fit)
{
  if (!canReplace() || busy_ || !current()) return;
  cancel();
  const QFileInfo info(file.toLocalFile());
  if (!file.isLocalFile() || !info.isFile() || info.suffix().compare(QStringLiteral("stl"), Qt::CaseInsensitive)) {
    fail(tr("请选择单个封闭实体的 STL 文件。"));
    return;
  }
  busy_ = true;
  emit changed();
  render(info.absoluteFilePath(), info.completeBaseName(), Fit(fit));
}

void Vibe3DViewModel::render(const QString &file, const QString &name, Fit fit)
{
  runPreview([target = target_, file, name, fit, joint = contact_] {
    return previewPart(target, file, name, fit, joint);
  });
}

void Vibe3DViewModel::sculpt(int mode, double mm)
{
  if (busy_ || !current() || !selectedFaces()) return;
  ++generation_;
  preview_ = {};
  error_.clear();
  busy_ = true;
  const auto name = project_->objectVolumeName(target_.object, target_.volume);
  runPreview([target = target_, map = maps_.at(mask_.view), region = mask_, mode, mm, name] {
    return sculptPart(target, map, region, mode, mm, name);
  });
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
    preview_ = std::move(r);
    busy_ = false;
    emit changed();
  });
  watch->setFuture(QtConcurrent::run(std::move(worker)));
}

QString Vibe3DViewModel::image(int view, bool after) const
{
  return preview_.images.value(view + (after ? 4 : 0));
}

bool Vibe3DViewModel::apply()
{
  if (!current() || !ready()) return false;
  // The command synchronously emits projectChanged, so detach the draft first.
  auto target = target_;
  auto preview = preview_;
  close();
  if (commitPart(project_, editor_, target, preview)) return true;
  fail(tr("目标已变化，请重新打开 Vibe 3D。"));
  return false;
}
}
