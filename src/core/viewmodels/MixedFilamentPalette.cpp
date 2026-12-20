#include "core/viewmodels/MixedFilamentEditor.h"
#include "core/viewmodels/ConfigViewModel.h"
#include "core/viewmodels/EditorViewModel.h"
#include "core/services/MixedFilamentService.h"

#include <QFutureWatcher>
#include <QScopedValueRollback>

#include <algorithm>
#include <cmath>

namespace MF = OWzx::MixedFilamentService;
namespace CR = OWzx::ColorRecipe;

static QString baseColorLabel(const QString &name)
{
  if (name == "Cyan") return MixedFilamentEditor::tr("Cyan");
  if (name == "Magenta") return MixedFilamentEditor::tr("Magenta");
  if (name == "Yellow") return MixedFilamentEditor::tr("Yellow");
  if (name == "White") return MixedFilamentEditor::tr("White");
  if (name == "Red") return MixedFilamentEditor::tr("Red");
  if (name == "Blue") return MixedFilamentEditor::tr("Blue");
  return name;
}

QString MixedFilamentEditor::errorText(Error error) const
{
  switch (error) {
  case Error::None: case Error::Cancelled: return {};
  case Error::MissingRecipes: case Error::InvalidRecipes:
    return tr("参考色表缺失或损坏。请修复安装后重新加载。");
  case Error::MissingSpectra: case Error::InvalidSpectra:
    return tr("光谱数据缺失或损坏。请修复安装后重新加载。");
  case Error::MissingObserver: case Error::InvalidObserver:
    return tr("标准观察者数据缺失或损坏。请修复安装后重新加载。");
  case Error::UnsupportedMaterial:
    return tr("标准色组需要 PLA Basic 或 Hyper PLA。请更换材质或选择项目耗材。");
  case Error::InsufficientFilaments:
    return tr("符合条件的实体卷不足。请添加同系列耗材或显示缺卷建议。");
  case Error::NoFeasibleRecipe:
    return tr("当前层高无法容纳配方。请调整最小子层厚度或层高。");
  case Error::NoMatchingSpectrum:
    return tr("找不到对应光谱。请检查耗材系列和颜色。");
  case Error::InvalidInput:
    return tr("请核对颜色及耗材是否属于所选色组，或切换到项目耗材。");
  }
  return {};
}

QVariantMap MixedFilamentEditor::search() const
{
  QStringList missing;
  bool blocked = false;
  if (selected_ >= 0 && selected_ < results_.size()) {
    const auto &choice = results_[selected_];
    for (const auto &item : choice.components)
      if (item.missing())
        missing.append(tr("%1 · %2 %3 %4").arg(materials_.value(material_), baseColorLabel(item.baseColor),
                                                item.color.name().toUpper(), item.productId).trimmed());
    blocked = config_->filamentSlotCount() + missing.size()
                + int(choice.components.size() > 1 && slot_ < 0) > config_->filamentSlotLimit();
  }
  const auto color = target_.size() == 7 && target_.startsWith('#') && QColor::isValidColorName(target_)
                   ? target_ : QString();
  return {{"targetColor", color}, {"mode", int(mode_)}, {"material", material_}, {"target", target_},
          {"availableOnly", availableOnly_}, {"tolerance", tolerance_}, {"selected", selected_},
          {"error", searchError_}, {"busy", busy_}, {"limited", limited_},
          {"missing", missing}, {"blocked", blocked}, {"minimum", searchMinimum()}};
}

int MixedFilamentEditor::searchMinimum() const
{
  if (!sublayers_ || minimum_ == 0)
    return 10;
  if (height_ <= 0 || minimum_ > height_)
    return 100;
  return std::clamp(int(std::ceil(100. * minimum_ / height_ - 1e-6)), 10, 100);
}

void MixedFilamentEditor::cancelSearch()
{
  ++revision_;
  debounce_.stop();
  pending_.cancel();
  busy_ = limited_ = false;
  searchError_.clear();
  selected_ = -1;
  results_.clear();
  candidates_.clear();
  emit candidatesChanged();
}

void MixedFilamentEditor::scheduleSearch()
{
  manual_ = false;
  cancelSearch();
  if (!target_.isEmpty() && active_ && !stale_) {
    if (target_.size() != 7 || !target_.startsWith('#') || !QColor::isValidColorName(target_))
      searchError_ = tr("请按 #RRGGBB 输入六位十六进制颜色。");
    else if (materials_.value(material_).isEmpty())
      searchError_ = tr("请先选择具有材料类型的耗材预设。");
    else if (catalog_) {
      busy_ = true;
      debounce_.start();
    }
  }
  emit searchChanged();
  updatePreview();
}

void MixedFilamentEditor::runSearch()
{
  if (!active_ || stale_ || !catalog_)
    return;
  CR::Request request;
  request.revision = revision_;
  request.mode = mode_;
  request.filaments = rolls_;
  request.target = QColor(target_);
  request.material = materials_.value(material_);
  request.excludedId = rolls_.value(excluded_).id;
  request.availableOnly = availableOnly_;
  request.tolerance = tolerance_;
  request.minPercent = searchMinimum();
  auto *watch = new QFutureWatcher<Result>(this);
  connect(watch, &QFutureWatcherBase::finished, this, [this, watch, requestId = revision_] {
    watch->deleteLater();
    if (!active_ || stale_ || watch->isCanceled() || requestId != revision_)
      return;
    if (!currentPool()) {
      invalidate();
      return;
    }
    const auto result = watch->result();
    if (result.revision == revision_)
      present(result);
  });
  pending_ = MF::recommendColor(std::move(request), catalog_);
  watch->setFuture(pending_);
}

void MixedFilamentEditor::present(const Result &result)
{
  busy_ = false;
  limited_ = result.poolLimited;
  searchError_ = errorText(result.error);
  results_ = result.candidates;
  if (result.nearestSingle && (results_.isEmpty() || !results_.front().ready()
         || results_.front().components.size() != 1))
    results_.insert(std::min(1, int(results_.size())), *result.nearestSingle);
  const auto presets = config_->slotFilamentPresetValues();
  for (const auto &candidate : std::as_const(results_)) {
    double price = 0;
    bool priced = candidate.ready();
    QStringList parts;
    for (const auto &item : candidate.components) {
      const auto values = presets.value(item.id.toInt()-1);
      const double density = firstNumeric(values.value("filament_density"));
      const double cost = firstNumeric(values.value("filament_cost"));
      priced &= density > 0 && cost >= 0 && std::isfinite(cost) && std::isfinite(density)
             && values.contains("filament_cost");
      price += (item.percent / 100.) * density * cost / 1000.;
      const auto id = item.missing() ? tr("缺 %1").arg(baseColorLabel(item.baseColor)) : tr("槽 %1").arg(item.id);
      parts.append(tr("%1 · %2%").arg(id).arg(item.percent));
    }
    const auto kind = provenance(candidate.prediction.source);
    candidates_.append(QVariantMap{{"cost",priced ? price : -1.},
      {"single",candidate.components.size()==1}, {"color", candidate.prediction.color.rgb.name().toUpper()},
      {"description", parts.join(" + ")}, {"ready", candidate.ready()},
      {"source", sourceLabel(modeKey() + '/' + kind)}, {"within", candidate.withinTolerance},
      {"delta", QString::number(candidate.deltaE00, 'f', 2)}});
  }
  emit candidatesChanged();
  if (!results_.isEmpty())
    chooseCandidate(0);
  else {
    emit searchChanged();
    updatePreview();
  }
}

void MixedFilamentEditor::choosePriority(int priority)
{
  int best = -1;
  double score = std::numeric_limits<double>::infinity();
  for (int i=0; i<results_.size(); ++i) {
    const auto &candidate = results_.at(i);
    if (!candidate.ready() || (priority==2 && candidate.components.size()!=1)) continue;
    const double cost = candidates_.at(i).toMap().value("cost").toDouble();
    if (priority==1 && (!candidate.withinTolerance || cost<0)) continue;
    const double value = priority==1 ? cost : candidate.deltaE00;
    if (value<score) { best = i; score = value; }
  }
  if (best>=0) chooseCandidate(best);
}

void MixedFilamentEditor::chooseCandidate(int index)
{
  if (stale_ || index < 0 || index >= results_.size())
    return;
  const auto &choice = results_.at(index);
  manual_ = false;
  selected_ = index;
  emit searchChanged();
  if (choice.ready()) {
    Suggestion value;
    for (const auto &part : choice.components) {
      value.ids.append(part.id.toInt());
      value.ratios.append(part.percent);
    }
    select(value);
  } else {
    updatePreview();
  }
}

void MixedFilamentEditor::confirmRolls()
{
  if (!active_ || stale_ || !editor_ || writing_ || selected_ < 0 || selected_ >= results_.size()
      || results_.at(selected_).ready() || search().value("blocked").toBool())
    return;
  if (!currentPool() || !objCurrent()) {
    invalidate();
    return;
  }
  int reference = -1;
  for (int i = 0; i < rolls_.size(); ++i) {
    const auto &roll = rolls_.at(i);
    if (roll.available && roll.material == materials_.value(material_)) {
      reference = i;
      break;
    }
  }
  if (reference < 0) {
    invalidate();
    return;
  }
  QStringList additions;
  for (const auto &part : results_.at(selected_).components)
    if (part.missing())
      additions.append(part.color.name().toUpper());
  {
    QScopedValueRollback guard(writing_, true);
    if (!editor_->addMixedFilamentRolls(reference, additions)) {
      fail(tr("未添加耗材。请检查可用槽位、涂面映射和冲刷设置。"));
      return;
    }
  }
  if (objRow_ >= 0 && !editor_->syncObjRecipe(objRow_, -1, int(additions.size()))) {
    invalidate();
    return;
  }
  if (slot_ >= 0)
    slot_ += int(additions.size());
  readPool();
  scheduleSearch();
  changed(true);
}

void MixedFilamentEditor::setTarget(const QString &hex)
{
  if (target_ == hex) return;
  target_ = hex;
  if (target_.isEmpty() && ids_.size() == 1)
    setCount(2);
  scheduleSearch();
}

void MixedFilamentEditor::setMode(int mode)
{
  if (mode < 0 || mode > 2 || mode_ == Mode(mode)) return;
  mode_ = Mode(mode);
  original_ = false;
  scheduleSearch();
  changed(true);
}

void MixedFilamentEditor::setMaterial(int index)
{
  if (index < 0 || index >= materials_.size() || index == material_) return;
  material_ = index;
  scheduleSearch();
}

void MixedFilamentEditor::setAvailableOnly(bool enabled)
{
  availableOnly_ = enabled;
  scheduleSearch();
}

void MixedFilamentEditor::setTolerance(int value)
{
  tolerance_ = std::clamp(value, 0, 100);
  scheduleSearch();
}

void MixedFilamentEditor::select(const Suggestion &choice)
{
  ids_ = choice.ids;
  ratios_ = choice.ratios;
  original_ = compatible_ = gradient_ = perPart_ = reverse_ = enable_ = false;
  anchors_.clear();
  curveEdited_ = ratiosEdited_ = true;
  changed(true);
}

void MixedFilamentEditor::chooseSuggestion(int index)
{
  if (index < 0 || index >= suggestions_.size()) return;
  const auto choice = suggestions_.at(index);
  setTarget({});
  select(choice);
}

void MixedFilamentEditor::manualEdit()
{
  original_ = false;
  if (manual_ && !busy_ && selected_ < 0)
    return;
  if (busy_)
    cancelSearch();
  selected_ = -1;
  manual_ = true;
  emit searchChanged();
}

void MixedFilamentEditor::setComponent(int row, int id)
{
  if (ids_.size() < 2 || row < 0 || row >= ids_.size() || id < 1 || id > rolls_.size() || ids_[row] == id)
    return;
  ids_[row] = id;
  manualEdit();
  changed(true);
}

void MixedFilamentEditor::setCount(int count)
{
  if (count < 2 || count > 3 || (count == ids_.size() && !compatible_) || gradient_)
    return;
  ids_.resize(count);
  for (int &id : ids_) {
    if (id != 0) continue;
    for (int i = 0; i < rolls_.size(); ++i)
      if (!ids_.contains(i + 1) && i != excluded_ && rolls_[i].material == rolls_.value(ids_.first() - 1).material) {
        id = i + 1;
        break;
      }
  }
  ratios_ = count == 2 ? QList<int>{50, 50} : QList<int>{33, 33, 34};
  manualEdit();
  compatible_ = false;
  ratiosEdited_ = true;
  changed(true);
}

void MixedFilamentEditor::setPercent(int row, int value)
{
  if (row < 0 || row >= ratios_.size() || ratios_.size() < 2 || gradient_)
    return;
  const int floor = compatible_ ? 1 : 10;
  value = std::clamp(value, floor, 100 - floor * (int(ratios_.size()) - 1));
  if (ratios_[row] == value) return;
  int remaining = 100 - value;
  ratios_[row] = value;
  QList<int> others;
  int sum = 0;
  for (int i = 0; i < ratios_.size(); ++i)
    if (i != row) {
      others.append(i);
      sum += ratios_[i];
    }
  int correction = remaining;
  for (int i : others) {
    ratios_[i] = std::max(floor, qRound(double(remaining) * ratios_[i] / std::max(1, sum)));
    correction -= ratios_[i];
  }
  while (correction != 0) {
    const int largest = *std::max_element(others.begin(), others.end(),
        [this](int a, int b) { return ratios_[a] < ratios_[b]; });
    ratios_[largest] += correction > 0 ? 1 : -1;
    correction += correction > 0 ? -1 : 1;
  }
  manualEdit();
  ratiosEdited_ = true;
  changed();
}

// Map from the visible triangle (A top, B left, C right) to the simplex
// with a reserved minimum for every component. Clamp drags at the edges.
QList<int> MixedFilamentEditor::pickerWeights(double x, double y) const
{
  const int floor = compatible_ ? 1 : 10;
  x = std::clamp(x, 0., 1.);
  y = std::clamp(y, 0., 1.);
  if (ids_.size() == 2) {
    const int b = floor + qRound(x * (100 - 2 * floor));
    return {100 - b, b};
  }
  const int rest = 100 - 3 * floor;
  const int a = floor + qRound((1 - y) * rest);
  const int c = floor + std::min(100 - a - 2 * floor, qRound(std::clamp(x - .5 * (1 - y), 0., y) * rest));
  return {a, 100 - a - c, c};
}

void MixedFilamentEditor::pick(double x, double y)
{
  if (gradient_ || (ids_.size() != 2 && ids_.size() != 3) || !std::isfinite(x) || !std::isfinite(y))
    return;
  auto weights = pickerWeights(x, y);
  if (weights == ratios_) return;
  ratios_ = std::move(weights);
  manualEdit();
  ratiosEdited_ = true;
  changed();
}

void MixedFilamentEditor::rebuildPalette()
{
  suggestions_.clear();
  QVariantList options;
  QStringList cells;
  const int count = int(ids_.size());
  const int steps = count == 2 ? 48 : 18;
  if (catalog_ && !stale_ && (count == 2 || count == 3) && !gradient_) {
    // Bounded colour samples, independent of pointer motion.
    if (validationError().isEmpty()) {
      for (int row = count == 2 ? steps : 0; row <= steps; ++row)
        for (int column = 0; column <= row; ++column) {
          const auto weights = pickerWeights((.5 * (steps - row) + column) / steps, double(row) / steps);
          const auto prediction = predict(ids_, weights);
          if (prediction.error == Error::None)
            cells.append(prediction.color.rgb.name());
        }
    }
    const auto add = [&](const QList<int> &ids, const QList<int> &ratios) {
      const auto prediction = predict(ids, ratios);
      if (prediction.error != Error::None) return;
      suggestions_.append({ids, ratios});
      QStringList detail;
      for (int i = 0; i < ids.size(); ++i)
        detail.append(tr("槽 %1 · %2%").arg(ids[i]).arg(ratios[i]));
      options.append(QVariantMap{{"color", prediction.color.rgb.name().toUpper()},
                                  {"description", detail.join(" + ")}});
    };
    QList<int> eligible;
    for (int i = 0; i < rolls_.size(); ++i)
      if (i != excluded_ && rolls_[i].available && !rolls_[i].material.isEmpty()
          && !rolls_[i].material.endsWith("-S") && !rolls_[i].material.startsWith("Sup.")
          && (mode_ == Mode::Project || predict({i + 1}, {100}).error == Error::None))
        eligible.append(i + 1);
    for (int a : eligible) {
      if (options.size() >= 100) break;
      for (int b : eligible) {
        if (options.size() >= 100) break;
        if (a >= b || rolls_[a - 1].material != rolls_[b - 1].material) continue;
        if (count == 2) add({a, b}, {50, 50});
        else for (int c : eligible) {
          if (options.size() >= 100) break;
          if (b >= c || rolls_[a - 1].material != rolls_[c - 1].material) continue;
          for (int i = 0; i < 3 && options.size() < 100; ++i) {
            QList<int> ratios{25, 25, 25};
            ratios[i] = 50;
            add({a, b, c}, ratios);
          }
        }
      }
    }
  }
  palette_ = {{"steps", steps}, {"cells", cells}, {"suggestions", options}};
  emit paletteChanged();
}

void MixedFilamentEditor::setGradient(bool enabled)
{
  if (ids_.size() != 2 || gradient_ == enabled) return;
  if (enabled)
    setTarget({});
  gradient_ = enabled;
  manualEdit();
  if (enabled && anchors_.isEmpty())
    resetCurve();
  changed(true);
}

void MixedFilamentEditor::setPerPart(bool enabled)
{
  perPart_ = enabled;
  manualEdit();
  changed();
}

void MixedFilamentEditor::setEnableSublayers(bool enabled)
{
  enable_ = enabled && !sublayers_;
  changed();
}

void MixedFilamentEditor::setSample(int percent)
{
  sample_ = std::clamp(percent, 0, 100);
  changed();
}

void MixedFilamentEditor::reverseGradient()
{
  reverse_ = !reverse_;
  for (auto &item : anchors_) {
    auto a = item.toMap();
    a["y"] = 1. - a.value("y").toDouble();
    for (const auto &key : {"mIn", "mOut"})
      if (a.contains(key)) a[key] = -a[key].toDouble();
    item = a;
  }
  manualEdit();
  curveEdited_ = true;
  changed();
}

void MixedFilamentEditor::resetCurve()
{
  anchors_ = {MF::gradientAnchor(0, reverse_ ? .1 : .9), MF::gradientAnchor(1, reverse_ ? .9 : .1)};
  manualEdit();
  curveEdited_ = true;
  changed();
}

int MixedFilamentEditor::moveAnchor(int index, double x, double y)
{
  if (!gradient_ || anchors_.size() < 2 || !std::isfinite(x) || !std::isfinite(y))
    return -1;
  constexpr double gap = .005;
  if (index < 0) {
    index = 1;
    while (index < anchors_.size() && anchors_[index].toMap().value("x").toDouble() < x)
      ++index;
    if (index >= anchors_.size() || anchors_[index].toMap().value("x").toDouble() - x < gap
        || x - anchors_[index - 1].toMap().value("x").toDouble() < gap)
      return -1;
    anchors_.insert(index, MF::gradientAnchor(x, std::clamp(y, .1, .9)));
  } else if (index < anchors_.size()) {
    auto item = anchors_[index].toMap();
    if (index > 0 && index + 1 < anchors_.size()) {
      const double lo = anchors_[index - 1].toMap().value("x").toDouble() + gap;
      const double hi = anchors_[index + 1].toMap().value("x").toDouble() - gap;
      if (lo <= hi)
        item["x"] = std::clamp(x, lo, hi);
    }
    item["y"] = std::clamp(y, .1, .9);
    anchors_[index] = item;
  } else return -1;
  manualEdit();
  curveEdited_ = true;
  changed();
  return index;
}

void MixedFilamentEditor::removeAnchor(int index)
{
  if (index <= 0 || index >= anchors_.size() - 1) return;
  anchors_.removeAt(index);
  manualEdit();
  curveEdited_ = true;
  changed();
}
