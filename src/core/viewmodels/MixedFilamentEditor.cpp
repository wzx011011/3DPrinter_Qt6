#include <libslic3r/FilamentMixer.hpp>

#include "core/viewmodels/MixedFilamentEditor.h"
#include "core/viewmodels/ConfigViewModel.h"
#include "core/viewmodels/EditorViewModel.h"
#include "core/services/MixedFilamentService.h"
#include "core/services/PresetService.h"
#include "core/services/ProjectService.h"

#include <QFutureWatcher>
#include <QScopedValueRollback>
#include <QtConcurrent/QtConcurrentRun>

#include <algorithm>
#include <cmath>
#include <numeric>

namespace MF = OWzx::MixedFilamentService;
namespace CR = OWzx::ColorRecipe;
namespace {
QVariantList numbers(const QList<int> &values)
{
  QVariantList list;
  for (int value : values)
    list.append(value);
  return list;
}

CR::Mode parseMode(const QString &name)
{
  if (name == "CMYW") return CR::Mode::CMYW;
  if (name == "RYBW") return CR::Mode::RYBW;
  return CR::Mode::Project;
}

QString hex(const QColor &color)
{
  return color.isValid() ? color.name().toUpper() : QString();
}
}

QString MixedFilamentEditor::provenance(CR::Source source)
{
  switch (source) {
  case CR::Source::Single: return "single";
  case CR::Source::Measured: return "measured";
  case CR::Source::Interpolated: return "interpolated";
  case CR::Source::Spectral: return "spectral";
  case CR::Source::Pigment: return "pigment";
  }
  return {};
}

MixedFilamentEditor::MixedFilamentEditor(ConfigViewModel *config)
  : QObject(config), config_(config)
{
  debounce_.setSingleShot(true);
  debounce_.setInterval(160);
  connect(&debounce_, &QTimer::timeout, this, &MixedFilamentEditor::runSearch);
  connect(config, &ConfigViewModel::sliceAffectingConfigChanged, this, &MixedFilamentEditor::invalidate);
  if (config->presetService_)
    connect(config->presetService_, &PresetService::presetsChanged, this, &MixedFilamentEditor::invalidate);
  if (auto *project = config->projectService_) {
    connect(project, &ProjectService::loadingChanged, this, &MixedFilamentEditor::invalidate);
    connect(project, &ProjectService::projectChanged, this, &MixedFilamentEditor::invalidate);
  }
}

MixedFilamentEditor::~MixedFilamentEditor()
{
  pending_.cancel();
}

void MixedFilamentEditor::invalidate()
{
  if (!active_ || writing_ || stale_)
    return;
  stale_ = true;
  cancelSearch();
  emit staleChanged();
  emit searchChanged();
  updatePreview();
}

void MixedFilamentEditor::end()
{
  active_ = false;
  ++studyGeneration_;
  studying_ = false;
  cancelSearch();
  editor_.clear();
}

void MixedFilamentEditor::readPool()
{
  rolls_.clear();
  materials_.clear();
  presetNames_.clear();
  QStringList names, colors, labels;
  const auto count = config_->physicalFilamentSlotCount();
  for (int i = 0; i < count; ++i) {
    const auto material = config_->recipeMaterialAt(i);
    const auto color = config_->filamentColourForSlot(i);
    const auto name = config_->filamentPresetForSlot(i);
    if (!material.isEmpty() && !materials_.contains(material))
      materials_.append(material);
    // These IDs are scoped to the immutable pool. Every project/slot change
    // invalidates the revision, even if slot numbers are reused.
    rolls_.append(Filament{QString::number(i + 1), QColor(color), material,
                           !name.isEmpty() && !config_->isMixedFilamentSlot(i)});
    presetNames_.append(name);
    names.append(tr("%1 · %2").arg(i + 1).arg(name));
    colors.append(color);
    labels.append(QString::number(i + 1));
  }
  const auto &global = config_->globalOptionValues_;
  nozzle_ = firstNumeric(config_->mergedConfigValues().value("nozzle_diameter"), true);
  height_ = global.value("layer_height", config_->layerHeight()).toDouble();
  minimum_ = global.value("mixed_color_min_sublayer_height", 0.02).toDouble();
  sublayers_ = global.value("enable_mixed_color_sublayer", false).toBool();
  const bool shared = global.value("single_extruder_multi_material").toBool()
      || global.value("manual_filament_change").toBool() || global.value("multicolor_method").toBool()
      || config_->filamentActionMenuAvailable();
  const QString guidance = shared
    ? tr("按项目耗材预测。请核对实际装料和换料设置，首层使用整层。")
    : tr("切片前请为各实体卷分配等径喷嘴，或在打印机设置中启用多材料或手动换料。");
  pool_ = {{"printer", config_->currentPrinterPreset()}, {"nozzle", nozzle_}, {"guidance", guidance},{"names", names}, {"colors", colors}, {"labels", labels}, {"materials", materials_},
           {"sublayers", sublayers_}, {"height", height_}, {"minimum", minimum_},
           {"source", excluded_}, {"slot", slot_}, {"count", count},
           {"limit", config_->filamentSlotLimit()}};
  emit poolChanged();
}

void MixedFilamentEditor::begin(QObject *editor, int slot, int source, const QString &target, int objRow)
{
  end();
  editor_ = qobject_cast<EditorViewModel *>(editor);
  active_ = true;
  stale_ = false;
  emit staleChanged();
  slot_ = slot;
  excluded_ = source;
  objRow_ = objRow;
  readPool();
  ids_.clear();
  ratios_.clear();
  anchors_.clear();
  gradient_ = perPart_ = reverse_ = compatible_ = enable_ = false;
  manual_ = ratiosEdited_ = curveEdited_ = false;
  sample_ = 50;
  availableOnly_ = false;
  tolerance_ = 2;
  original_ = slot >= 0 && config_->isMixedFilamentSlot(slot);
  savedSource_ = config_->filamentMixedSources_.value(slot);
  savedColor_ = original_ ? config_->filamentColourForSlot(slot) : QString();
  savedRatios_ = config_->filamentMixedSublayerRatios_.value(slot);
  mode_ = parseMode(savedSource_.section('/', 0, 0));
  if (original_) {
    const auto entry = config_->mixedFilamentEditorContext(slot).value("existing").toMap();
    for (const auto &v : entry.value("components").toList())
      ids_.append(v.toInt());
    for (const auto &v : entry.value("ratiosPercent").toList())
      ratios_.append(v.toInt());
    gradient_ = entry.value("gradient").toBool();
    perPart_ = entry.value("perPart").toBool();
    reverse_ = entry.value("gradientDirection").toInt() == 1;
    if (gradient_)
      anchors_ = MF::effectiveGradientCurve(entry.value("curveText").toString(),
                                             entry.value("gradientRange").toString());
    compatible_ = ids_.size() > 3 || MF::ratiosPercentFromText(savedRatios_) != ratios_
                  || std::accumulate(ratios_.cbegin(), ratios_.cend(), 0) != 100
                  || std::any_of(ratios_.cbegin(), ratios_.cend(), [](int value) { return value < 10; });
  } else {
    for (int i = 0; i < rolls_.size() && ids_.size() < 2; ++i)
      if (i != excluded_ && (ids_.isEmpty() || rolls_.at(ids_.first() - 1).material == rolls_.at(i).material))
        ids_.append(i + 1);
    ids_.resize(2);
    ratios_ = {50, 50};
  }
  target_ = excluded_ >= 0 ? hex(rolls_.value(excluded_).color) : target;
  const int reference = excluded_ >= 0 ? excluded_ : ids_.value(0) - 1;
  material_ = std::max(0, int(materials_.indexOf(rolls_.value(reference).material)));
  if (!editor_ || (slot >= 0 && !original_) || (source >= rolls_.size())
      || (config_->projectService_ && config_->projectService_->loading()) || !objCurrent())
    invalidate();
  changed(true);
  scheduleSearch();
  ensureCatalog();
}

void MixedFilamentEditor::reloadCatalog()
{
  if (!active_ || stale_)
    return;
  cancelSearch();
  catalog_.reset();
  ensureCatalog();
  changed(true);
  emit searchChanged();
}

void MixedFilamentEditor::ensureCatalog()
{
  if (catalog_ || loading_)
    return;
  loading_ = true;
  auto *watch = new QFutureWatcher<Catalog>(this);
  connect(watch, &QFutureWatcherBase::finished, this, [this, watch, generation = ++load_] {
    watch->deleteLater();
    if (generation != load_)
      return;
    loading_ = false;
    catalog_ = watch->result();
    if (config_->refreshPendingMixes()) {
      config_->refreshDynamicEnumOptions();
      if (auto *editor = config_->m_editorVm.data()) {
        editor->syncFilamentColours();
        emit editor->paintDataChanged();
        emit editor->sliceReadinessChanged();
      }
      emit config_->stateChanged();
      emit config_->sliceAffectingConfigChanged();
    }
    if (active_ && !stale_) {
      changed(true);
      scheduleSearch();
    }
  });
  watch->setFuture(QtConcurrent::run([] { return Catalog::load(); }));
}

QString MixedFilamentEditor::modeKey() const
{
  if (mode_ == Mode::CMYW) return "CMYW";
  if (mode_ == Mode::RYBW) return "RYBW";
  return "Project";
}

QString MixedFilamentEditor::sourceLabel(const QString &source)
{
  if (source.isEmpty())
    return tr("原工程 · 来源未知");
  const auto mode = source.section('/', 0, 0);
  const auto kind = source.section('/', 1, 1);
  const auto label = mode == "Project" ? tr("项目耗材") : mode;
  if (kind == "measured") return tr("%1 · 参考表实测").arg(label);
  if (kind == "interpolated") return tr("%1 · 参考表插值").arg(label);
  if (kind == "spectral") return tr("%1 · 参考光谱预测").arg(label);
  if (kind == "pigment") return tr("%1 · 颜料模型估算").arg(label);
  if (kind == "single") return tr("%1 · 单色").arg(label);
  if (kind == "gradient") return tr("%1 · 高度渐变估算").arg(label);
  if (kind == "pending") return tr("%1 · 等待色表").arg(label);
  if (kind == "invalid") return tr("%1 · 请重新配色").arg(label);
  return tr("未知来源");
}

QString MixedFilamentEditor::predictSlot(const QList<int> &ids, const QList<int> &ratios,
                                         const QString &mode, QString &source) const
{
  if (!catalog_ || (mode != "Project" && mode != "CMYW" && mode != "RYBW"))
    return {};
  QList<Filament> selected;
  for (int id : ids) {
    if (id <= 0 || id > config_->physicalFilamentSlotCount())
      return {};
    selected.append(Filament{QString::number(id), QColor(config_->filamentColourForSlot(id - 1)),
                             config_->recipeMaterialAt(id - 1)});
  }
  const auto result = catalog_->predict(parseMode(mode), selected, ratios);
  if (result.error != Error::None)
    return {};
  source = mode + '/' + provenance(result.source);
  return hex(result.color.rgb);
}

MixedFilamentEditor::Prediction MixedFilamentEditor::predict(const QList<int> &ids,
                                                             const QList<int> &weights) const
{
  if (!catalog_)
    return {Error::InvalidInput};
  QList<Filament> items;
  for (int id : ids)
    items.append(rolls_.value(id - 1));
  return catalog_->predict(mode_, items, weights);
}

QVariantMap MixedFilamentEditor::draft() const
{
  const int floor = compatible_ ? 1 : 10;
  QVariantList maxima;
  for (int i = 0; i < ratios_.size(); ++i)
    maxima.append(100 - floor * (int(ids_.size()) - 1));
  return {{"components", numbers(ids_)}, {"ratiosPercent", numbers(ratios_)},
          {"gradient", gradient_}, {"perPart", perPart_}, {"gradientDirection", int(reverse_)},
          {"curveAnchors", anchors_}, {"enableSublayers", enable_ && gradient_},
          {"preserveRatios", !ratiosEdited_}, {"preserveCurve", !curveEdited_},
          {"mode", ids_.size() > 3 ? QString() : modeKey()}, {"compatible", compatible_},
          {"minimum", floor}, {"maxima", maxima}, {"sample", sample_},
          {"original", original_}, {"savedRatios", ratiosEdited_ ? QString() : savedRatios_}};
}

QString MixedFilamentEditor::validationError() const
{
  if (stale_) return tr("工程、耗材或工艺已更改。请关闭后重新打开。");
  if (!editor_) return tr("请从准备页打开混色编辑器。");
  const bool single = ids_.size() == 1;
  if (single && slot_ >= 0)
    return tr("请在新增配方时复用单色，编辑混色槽需要至少两卷。");
  if (single && (selected_ < 0 || selected_ >= results_.size() || !results_[selected_].ready()
                 || ids_.front() > config_->filamentSlotLimit()))
    return tr("请重新选择可用的单色耗材。");
  if (!single && slot_ < 0 && config_->filamentSlotCount() >= config_->filamentSlotLimit())
    return tr("可涂装槽已满。请移除未使用的耗材或复用单色。");
  if (!single && (ids_.size() < 2 || rolls_.size() < 2))
    return tr("请在准备页添加两卷同材质耗材，或按目标色查找所需卷。");
  QSet<int> seen;
  QString material;
  for (int id : ids_) {
    if (id < 1 || id > rolls_.size() || !rolls_[id - 1].available)
      return tr("缺少实体卷。请选择有效耗材或先添加同材质卷。");
    if (seen.contains(id) || id - 1 == excluded_)
      return tr("请选择不同的实体卷，不能使用待拆解的耗材。");
    seen.insert(id);
    const auto &type = rolls_[id - 1].material;
    if (type.isEmpty() || type.startsWith("Sup.") || type.endsWith("-S") || (!material.isEmpty() && material != type))
      return tr("请选择同系列的非支撑材料，并核对耗材预设。");
    material = type;
  }
  if ((!ratiosEdited_ && slot_ >= 0 && MF::ratiosPercentFromText(savedRatios_) != ratios_)
      || ratios_.size() != ids_.size() || std::accumulate(ratios_.begin(), ratios_.end(), 0) != 100
      || *std::min_element(ratios_.begin(), ratios_.end()) < (compatible_ ? 1 : 10))
    return tr("原配比无法按整数显示。请明确调整比例或取消以保留原值。");
  if (gradient_ && ids_.size() != 2)
    return tr("高度渐变需要两种耗材。");
  return {};
}

void MixedFilamentEditor::changed(bool rebuild)
{
  emit draftChanged();
  if (rebuild)
    rebuildPalette();
  updatePreview();
}

void MixedFilamentEditor::updatePreview()
{
  QString error = validationError();
  QString color, source, effective, delta;
  QVariantList ramp, curve;
  const bool hasCandidate = selected_ >= 0 && selected_ < results_.size();
  const bool missing = hasCandidate && !results_[selected_].ready();
  if (missing && !stale_) {
    color = hex(results_[selected_].prediction.color.rgb);
    source = sourceLabel(modeKey() + '/' + provenance(results_[selected_].prediction.source));
    error = tr("此建议缺少实体卷。请先核对所需耗材。");
  }
  QList<int> weights = ratios_;
  if (error.isEmpty() && gradient_) {
    const auto first = hex(rolls_[ids_[0] - 1].color);
    const auto second = hex(rolls_[ids_[1] - 1].color);
    const auto serialized = MF::serializeGradientCurve(anchors_);
    curve = MF::gradientCurveSamples(serialized, {}, 80);
    ramp = MF::gradientRampColors(first, second, serialized, {}, 48);
    const int a = qRound(MF::sampleGradientRatio(anchors_, sample_ / 100.) * 100.);
    weights = {a, 100 - a};
    color = MF::blendMulti({first, second}, weights);
    source = tr("高度 %1% · 颜料模型估算").arg(sample_);
  } else if (error.isEmpty() && original_ && savedSource_.isEmpty()) {
    color = savedColor_;
    source = sourceLabel({});
  } else if (error.isEmpty() && ids_.size() > 3) {
    QStringList colors;
    for (int id : ids_) colors.append(hex(rolls_[id - 1].color));
    color = MF::blendMulti(colors, ratios_);
    source = tr("颜料模型估算");
  } else if (error.isEmpty() && catalog_) {
    const auto prediction = predict(ids_, ratios_);
    if (prediction.error != Error::None)
      error = errorText(prediction.error);
    else {
      color = hex(prediction.color.rgb);
      source = sourceLabel(modeKey() + '/' + provenance(prediction.source));
      if (QColor(target_).isValid())
        delta = tr("ΔE00 %1").arg(OWzx::ColorSpectrum::deltaE00(
            OWzx::ColorSpectrum::toLab(QColor(target_)), prediction.color.lab), 0, 'f', 2);
    }
  }
  if (original_ && savedSource_.endsWith("/invalid") && error.isEmpty())
    error = tr("原色组已失效，请重新选择组分或色组。");
  if (error.isEmpty() && (sublayers_ || (enable_ && gradient_)) && ids_.size() > 1) {
    const auto thickness = Slic3r::mixed_sublayer_heights(
        std::vector<double>(weights.begin(), weights.end()), height_, minimum_);
    if (thickness.empty())
      error = tr("层高不足。请增大层高、减少组分或降低最小子层厚度。");
    else {
      QStringList parts;
      for (double h : thickness)
        parts.append(tr("%1% (%2 mm)").arg(h * 100 / height_, 0, 'f', 1).arg(h, 0, 'f', 3));
      effective = tr("按常规层高 %1 mm 取样 · %2").arg(height_).arg(parts.join(" / "));
    }
  }
  if (!target_.isEmpty() && !stale_ && error.isEmpty()
      && (target_.size() != 7 || !target_.startsWith('#') || !QColor::isValidColorName(target_)))
    error = tr("请按 #RRGGBB 输入六位十六进制颜色。");
  if (!target_.isEmpty() && !hasCandidate && !manual_ && !stale_ && error.isEmpty())
    error = tr("请从搜索结果选择配方，或清空目标色后手动调色。");
  preview_ = {{"color", color}, {"source", source}, {"effective", effective}, {"delta", delta},
              {"curve", curve}, {"ramp", ramp}, {"error", error},
              {"loading", !catalog_}, {"single", ids_.size() == 1},
              {"valid", catalog_ && error.isEmpty() && !color.isEmpty() && !stale_}};
  emit previewChanged();
}

void MixedFilamentEditor::fail(const QString &message)
{
  preview_["error"] = message;
  emit previewChanged();
}

bool MixedFilamentEditor::currentPool() const
{
  if (config_->physicalFilamentSlotCount() != rolls_.size())
    return false;
  for (int i = 0; i < rolls_.size(); ++i)
    if (config_->filamentPresetForSlot(i) != presetNames_.at(i)
        || config_->recipeMaterialAt(i) != rolls_.at(i).material
        || QColor(config_->filamentColourForSlot(i)) != rolls_.at(i).color)
      return false;
  return true;
}

bool MixedFilamentEditor::objCurrent()
{
  return objRow_ < 0 || (editor_ && editor_->syncObjRecipe(objRow_));
}

int MixedFilamentEditor::accept()
{
  if (!active_ || writing_ || stale_ || !editor_ || !preview_.value("valid").toBool())
    return -1;
  if (!currentPool() || !objCurrent()) {
    invalidate();
    return -1;
  }
  int result = slot_;
  if (ids_.size() == 1)
    result = ids_.front() - 1;
  else if (!original_ || (gradient_ && enable_)) {
    auto data = draft();
    if (original_ && savedSource_.isEmpty())
      data["mode"] = QString();
    QScopedValueRollback guard(writing_, true);
    const auto response = editor_->commitMixedFilamentSlot(slot_, data);
    if (!response.value("ok").toBool()) {
      const auto errors = response.value("errors").toMap();
      fail(errors.isEmpty() ? tr("无法保存混色。请检查耗材、冲刷设置与工程状态后重试。")
                            : errors.constBegin().value().toString());
      return -1;
    }
    result = response.value("slot").toInt();
  }
  if (objRow_ >= 0 && !editor_->syncObjRecipe(objRow_, result + 1, 0, slot_ < 0 && ids_.size() > 1)) {
    invalidate();
    return -1;
  }
  return result;
}
