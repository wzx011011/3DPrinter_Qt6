#include <libslic3r/Model.hpp>
#include "core/services/MixedSurfaceStudy.h"
#include "core/viewmodels/MixedFilamentEditor.h"
#include "core/viewmodels/ConfigViewModel.h"
#include "core/viewmodels/editor/EditorViewModelInternal.h"

#include <cmath>
#include <QFutureWatcher>
#include <QScopedValueRollback>

namespace MS = OWzx::MixedSurface;
namespace {
bool occupied(EditorViewModel *editor)
{
  return !editor || editor->loading() || editor->importing() || editor->arranging()
      || editor->exporting() || editor->meshRepairBusy() || editor->textureDisplacementBusy();
}
}

// A study has one physical stripe width and one nozzle in its sample key.
// Refuse an ambiguous multi-nozzle setup instead of assuming tool zero.
double MixedFilamentEditor::firstNumeric(const QVariant &value, bool requireUniform)
{
  const auto values = value.typeId() == QMetaType::QVariantList || value.typeId() == QMetaType::QStringList
      ? value.toList() : QVariant(value.toString().split(';')).toList();
  double first = -1;
  for (qsizetype i = 0; i < values.size(); ++i) {
    bool ok = false;
    const double number = values.at(i).toDouble(&ok);
    if (!ok || !std::isfinite(number) || (i && !qFuzzyCompare(first, number)))
      return -1;
    first = number;
    if (!requireUniform)
      break;
  }
  return first;
}

bool MixedFilamentEditor::studyAvailable() const
{
  return active_ && !stale_ && !writing_ && editor_ && original_ && !gradient_ && !manual_
      && !ratiosEdited_ && !curveEdited_ && selected_ < 0 && currentPool()
      && validationError().isEmpty() && nozzle_ > 0 && height_ > 0
      && config_->isMixedFilamentSlot(slot_) && config_->filamentColourForSlot(slot_) == savedColor_;
}

bool EditorViewModel::commitStudyCoupon(Slic3r::Model *model)
{
  if (!model || !projectService_ || !m_undoManager) return false;
  auto *plate = projectService_->plateListConst()->currentPlate();
  if (!plate || plate->isLocked() || !plate->empty()) return false;
  auto cmd = std::make_unique<SceneSnapshotCommand>(tr("添加混色色卡"), projectService_);
  if (!projectService_->mergeImportedModelIntoCurrentPlate(model)) return false;
  cmd->setAfterState();
  m_undoManager->push(cmd.release());
  invalidateSliceResultsForCurrentPlate();
  emit projectService_->projectChanged();
  rebuildObjectEntriesFromService();
  refreshMeshCacheAndFitHint();
  emit stateChanged();
  return true;
}

bool EditorViewModel::commitStudyPaint(int index, const Slic3r::TriangleSelector &selector)
{
  if (!projectService_ || !m_undoManager) return false;
  constexpr int kind = int(PaintKind::Mmu);
  const auto before = projectService_->capturePaintSnapshot(index,0,kind);
  if (before.isEmpty()) return false;
  auto command = std::make_unique<PlateScopedPaintCommand>(index,0,kind,before,projectService_,this);
  if (!projectService_->writePaintToModelVolume(index,0,PaintKind::Mmu,selector)) return false;
  command->setNewResult(projectService_->capturePaintSnapshot(index,0,kind));
  m_undoManager->beginMacro(tr("曲面混色"));
  m_undoManager->push(command.release());
  m_undoManager->endMacro();
  resyncPaintSelector(index,0,kind);
  return true;
}

void MixedFilamentEditor::startStudy(bool coupon, bool hybrid)
{
  if (studying_) return;
  auto *project = config_->projectService_;
  auto *editor = editor_.data();
  if (!studyAvailable() || occupied(editor) || !project || editor->projectService() != project
      || (editor->sliceService_ && editor->sliceService_->blocksEditing())) {
    emit studyFinished(false,tr("请先保存固定比例配方，核对喷嘴和层高，待操作完成后重新打开。"));
    return;
  }
  const MS::Recipe recipe{slot_+1,ids_,ratios_,nozzle_,height_};
  const int plate = project->currentPlateIndex();
  if (coupon) {
    const auto *bed = project->plateListConst()->currentPlate();
    if (!bed || !bed->empty() || bed->isLocked()) {
      emit studyFinished(false,tr("请切换到未锁定的空盘。"));
      return;
    }
  }
  const int index = editor->m_primarySelectedSourceIndex;
  const auto capture = [this,index,recipe]() -> MS::Surface {
    auto *host = editor_.data();
    if (!host || host->m_selectedSourceIndices.size() != 1
        || !host->m_selectedSourceIndices.contains(index) || !host->projectService()) return {};
    auto *project = host->projectService();
    auto *model = project->rawModel();
    if (!model || index < 0 || size_t(index) >= model->objects.size()) return {};
    for (int n : project->platesForObjectInstances(index))
      if (project->isPlateLocked(n)) return {};
    auto *obj = model->objects[index];
    if (!obj || obj->volumes.size() != 1) return {};
    return MS::capture(*obj->volumes.front(),recipe);
  };
  const auto input = coupon ? MS::Surface{} : capture();
  if (!coupon && !input.mesh) {
    emit studyFinished(false,tr("请选择使用该配方、尚未涂色的单部件对象。所有副本须同向、同尺寸且未锁定。"));
    return;
  }
  const auto id = coupon ? 0 : project->objectStableId(index);
  const auto generation = ++studyGeneration_;
  studying_ = true;
  struct Output {
    std::unique_ptr<Slic3r::Model> chart;
    MS::Plan plan;
  };
  auto *job = new QFutureWatcher<std::shared_ptr<Output>>(this);
  connect(job,&QFutureWatcherBase::finished,this,[=] {
    job->deleteLater();
    if (generation != studyGeneration_) return;
    studying_ = false;
    const auto result = job->result();
    bool ok = false;
    if (result && studyAvailable() && !occupied(editor_.data()) && editor_.data() == editor
        && editor->projectService() == project && project->currentPlateIndex() == plate
        && !(editor->sliceService_ && editor->sliceService_->blocksEditing())) {
      QScopedValueRollback<bool> guard(writing_,true);
      if (coupon)
        ok = editor->commitStudyCoupon(result->chart.get());
      else if (result->plan.paint && capture() == input && project->objectStableId(index) == id)
        ok = editor->commitStudyPaint(index,*result->plan.paint);
    }
    emit studyFinished(ok,ok ? QString() : tr("未能应用。请检查当前选区、可用宽度和配方。"));
  });
  job->setFuture(QtConcurrent::run([recipe,coupon,hybrid,input] {
    auto result = std::make_shared<Output>();
    try {
      if (coupon) result->chart = MS::coupon(recipe,hybrid);
      else result->plan = MS::plan(input,recipe);
    } catch (const std::exception &) { return std::shared_ptr<Output>{}; }
    return result;
  }));
}

#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLockFile>
#include <QSettings>
#include <QStandardPaths>
#include <QUuid>

// A reference never consumes the held-out observation. A separate opaque
// identity per recipe, physical batch, geometry and process keeps reorders
// equivalent but prevents a new roll inheriting an old measurement.
QVariantMap MixedFilamentEditor::studySample(const QString &batch, const QString &surface,
    const QString &sample, const QString &color, const QString &target, int action)
{
  const auto error = [](const QString &message) { return QVariantMap{{"error",message}}; };
  if (!studyAvailable() || studying_ || config_->currentPrinterPreset().isEmpty())
    return error(tr("请先保存固定比例配方，核对喷嘴和层高，待操作完成后重新打开。"));
  const auto lots = batch.split('/');
  if (lots.size()!=ids_.size() || batch.size()>240 || surface.isEmpty() || surface.size()>32
      || std::any_of(lots.begin(),lots.end(),[](const auto &s){ return s.trimmed().isEmpty(); }))
    return error(tr("按配方顺序输入每卷的批次，用 / 分隔。"));
  QJsonArray rolls;
  for (int i=0; i<ids_.size(); ++i) {
    const int n = ids_[i]-1;
    rolls.append(QJsonArray{presetNames_.at(n),rolls_.at(n).material,rolls_.at(n).color.name(),
                            ratios_[i],lots[i].trimmed()});
  }
  const QJsonObject identity{{"printer",config_->currentPrinterPreset()},{"nozzle",nozzle_},
      {"height",height_},{"sub",sublayers_},{"minimum",minimum_},{"rolls",rolls},
      {"surface",surface},{"mode",modeKey()},{"proportions",savedRatios_}};
  const auto digest = QCryptographicHash::hash(QJsonDocument(identity).toJson(QJsonDocument::Compact),
                                                QCryptographicHash::Sha256).toHex();
  const auto folder = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
  const auto ioError = tr("无法读写本地色卡库，请稍后重试。");
  if (folder.isEmpty() || !QDir().mkpath(folder)) return error(ioError);
  const QString path = QDir(folder).filePath("mixed-samples.ini");
  QLockFile lock(path + ".writer");
  if (!lock.tryLock(0)) return error(ioError);
  QSettings db(path,QSettings::IniFormat);
  db.sync();
  if (db.status()!=QSettings::NoError) return error(ioError);
  const QString key = "v1/"+QString::fromLatin1(digest);
  QVariantList rows = db.value(key).toList();
  const QString name = sample.trimmed();
  const auto valid = [](const QString &hex) {
    return hex.size()==7 && hex.startsWith('#') && QColor(hex).isValid();
  };
  auto lastToken = [&]() { return rows.isEmpty() ? QString() : rows.last().toMap()["token"].toString(); };
  if (action==1 || action==3) {
    if (!valid(color) || !valid(target) || !valid(savedColor_) || name.isEmpty() || name.size()>64)
      return error(tr("请填写样本编号、目标色和实测色（#RRGGBB）。"));
    QVariantMap reference;
    for (const QVariant &v : rows) {
      const auto row = v.toMap();
      if (row.value("sample").toString()==name)
        return error(tr("样本编号已存在。请使用独立的新样本。"));
      if (!row.value("holdout").toBool()) reference = row;
    }
    if (action==3 && reference.isEmpty())
      return error(tr("请先记录同一批次与表面的基准样本。"));
    using namespace OWzx::ColorSpectrum;
    const auto distance = [&](const QString &ref) { return deltaE00(toLab(QColor(ref)),toLab(QColor(color))); };
    QVariantMap row{{"token",QUuid::createUuid().toString()},{"sample",name},{"actual",color},
       {"identity",identity.toVariantMap()},{"target",target},{"prediction",savedColor_},
       {"targetError",distance(target)},{"predictionError",distance(savedColor_)},{"holdout",action==3}};
    if (action==3) {
      row.insert("reference",reference["sample"]);
      row.insert("referenceError",distance(reference["actual"].toString()));
    }
    rows.append(row);
  } else if (action==2) {
    if (key!=lastSampleKey_ || lastSampleToken_.isEmpty() || lastToken()!=lastSampleToken_)
      return error(tr("记录已变更，请重新读取。"));
    rows.removeLast();
  } else if (action!=0) return error(ioError);
  if (action) {
    if (rows.isEmpty()) db.remove(key);
    else db.setValue(key,rows);
    db.sync();
    if (db.status()!=QSettings::NoError) return error(ioError);
    lastSampleToken_ = action==2 ? QString() : lastToken();
    lastSampleKey_ = key;
  }
  return {{"rows",rows},{"undo",key==lastSampleKey_ && !lastSampleToken_.isEmpty() && lastToken()==lastSampleToken_}};
}
