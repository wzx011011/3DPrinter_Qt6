#include "core/viewmodels/editor/EditorViewModelInternal.h"

#include "core/services/VariableLayerHeightService.h"
#include "core/services/UndoCommands.h"
#include "core/services/ProjectService.h"
#include "core/viewmodels/ConfigViewModel.h"

#include <libslic3r/Model.hpp>
#include <libslic3r/Slicing.hpp>

#include <QBuffer>
#include <QByteArray>
#include <QDataStream>

using namespace OWzx::EditorInternal;

static Slic3r::ModelObject *vlhObject(ProjectService *ps, int objectIndex)
{
  if (!ps || !ps->rawModel())
    return nullptr;
  Slic3r::Model *model = ps->rawModel();
  if (objectIndex < 0 || objectIndex >= int(model->objects.size()))
    return nullptr;
  return model->objects[size_t(objectIndex)];
}

static QByteArray captureProfile(Slic3r::ModelObject *obj)
{
  if (!obj) return {};
  QByteArray bytes;
  QDataStream ds(&bytes, QIODevice::WriteOnly);
  const auto profile = obj->layer_height_profile.get();
  ds << quint32(profile.size());
  for (double v : profile) ds << v;
  return bytes;
}

static void restoreProfile(Slic3r::ModelObject *obj, const QByteArray &bytes)
{
  if (!obj) { return; }
  if (bytes.isEmpty()) { obj->layer_height_profile.clear(); return; }
  QDataStream ds(bytes);
  quint32 n = 0;
  ds >> n;
  std::vector<double> profile;
  profile.reserve(n);
  for (quint32 i = 0; i < n && !ds.atEnd(); ++i) { double v = 0; ds >> v; profile.push_back(v); }
  if (profile.empty()) obj->layer_height_profile.clear();
  else obj->layer_height_profile.set(std::move(profile));
}

class VlhProfileCommand final : public QUndoCommand
{
public:
  VlhProfileCommand(ProjectService *ps, EditorViewModel *vm, int objectIndex,
                    QByteArray before, QByteArray after, const QString &text)
    : QUndoCommand(text), m_ps(ps), m_vm(vm), m_objectIndex(objectIndex),
      m_before(std::move(before)), m_after(std::move(after)) {}

  void undo() override { apply(m_before); }
  void redo() override {
    if (!m_first) { apply(m_after); return; }
    m_first = false; // first redo is already applied by caller
  }

private:
  void apply(const QByteArray &state)
  {
    if (!m_ps) return;
    Slic3r::ModelObject *obj = vlhObject(m_ps, m_objectIndex);
    if (!obj) return;
    restoreProfile(obj, state);
    if (m_vm)
      m_vm->invalidateSliceResultsForPlates(m_ps->platesForObjectInstances(m_objectIndex));
    QMetaObject::invokeMethod(m_ps, "projectChanged");
    if (m_vm) {
      emit m_vm->variableLayerHeightChanged();
      emit m_vm->stateChanged();
    }
  }

  ProjectService *m_ps = nullptr;
  EditorViewModel *m_vm = nullptr;
  int m_objectIndex = -1;
  QByteArray m_before;
  QByteArray m_after;
  bool m_first = true;
};

bool EditorViewModel::variableLayerHeightAvailable() const
{
  return projectService_ && projectService_->rawModel()
         && !m_selectedSourceIndices.isEmpty() && !hasSelectedVolume()
         && m_selectedSourceIndices.size() == 1;
}

bool EditorViewModel::variableLayerHeightHasProfile() const
{
  if (!variableLayerHeightAvailable()) return false;
  const int idx = m_primarySelectedSourceIndex;
  Slic3r::ModelObject *obj = vlhObject(projectService_, idx);
  return obj && !obj->layer_height_profile.empty();
}

double EditorViewModel::variableLayerHeightMinMm() const
{
  if (!variableLayerHeightAvailable()) return 0.08;
  Slic3r::ModelObject* obj = vlhObject(projectService_, m_primarySelectedSourceIndex);
  if (!obj) return 0.08;
  const auto p = OWzx::VariableLayerHeightService::makeSlicingParameters(*obj, configViewModel_ ? configViewModel_->mergedConfigValues() : QHash<QString,QVariant>{});
  return p.valid ? p.min_layer_height : 0.08;
}
double EditorViewModel::variableLayerHeightMaxMm() const
{
  if (!variableLayerHeightAvailable()) return 0.28;
  Slic3r::ModelObject* obj = vlhObject(projectService_, m_primarySelectedSourceIndex);
  if (!obj) return 0.28;
  const auto p = OWzx::VariableLayerHeightService::makeSlicingParameters(*obj, configViewModel_ ? configViewModel_->mergedConfigValues() : QHash<QString,QVariant>{});
  return p.valid ? p.max_layer_height : 0.28;
}
double EditorViewModel::variableLayerHeightDefaultMm() const
{
  if (!variableLayerHeightAvailable()) return 0.2;
  Slic3r::ModelObject* obj = vlhObject(projectService_, m_primarySelectedSourceIndex);
  if (!obj) return 0.2;
  const auto p = OWzx::VariableLayerHeightService::makeSlicingParameters(*obj, configViewModel_ ? configViewModel_->mergedConfigValues() : QHash<QString,QVariant>{});
  return p.valid ? p.layer_height : 0.2;
}
double EditorViewModel::variableLayerHeightObjectHeightMm() const
{
  if (!variableLayerHeightAvailable()) return 0.0;
  Slic3r::ModelObject* obj = vlhObject(projectService_, m_primarySelectedSourceIndex);
  if (!obj) return 0.0;
  const auto p = OWzx::VariableLayerHeightService::makeSlicingParameters(*obj, configViewModel_ ? configViewModel_->mergedConfigValues() : QHash<QString,QVariant>{});
  return p.valid ? p.object_print_z_uncompensated_height() : 0.0;
}

QVariantList EditorViewModel::variableLayerHeightSamples() const
{
  QVariantList out;
  if (!variableLayerHeightAvailable()) return out;
  const int idx = m_primarySelectedSourceIndex;
  Slic3r::ModelObject *obj = vlhObject(projectService_, idx);
  if (!obj) return out;
  const auto params = OWzx::VariableLayerHeightService::makeSlicingParameters(*obj, configViewModel_ ? configViewModel_->mergedConfigValues() : QHash<QString,QVariant>{});
  if (!params.valid) return out;
  const auto bands = OWzx::VariableLayerHeightService::sampleBands(*obj, params, 256);
  return OWzx::VariableLayerHeightService::bandsToVariantList(bands);
}

QVariantList EditorViewModel::variableLayerHeightBands() const
{
  return variableLayerHeightSamples();
}

QByteArray EditorViewModel::variableLayerHeightOverlayData() const
{
  QByteArray bytes;
  if (!variableLayerHeightAvailable()) return bytes;
  const int idx = m_primarySelectedSourceIndex;
  Slic3r::ModelObject *obj = vlhObject(projectService_, idx);
  if (!obj) return bytes;
  const auto params = OWzx::VariableLayerHeightService::makeSlicingParameters(*obj, configViewModel_ ? configViewModel_->mergedConfigValues() : QHash<QString,QVariant>{});
  if (!params.valid) return bytes;
  const auto bands = OWzx::VariableLayerHeightService::sampleBands(*obj, params, 512);
  const float hoverZ = float(m_variableLayerHeightHoverZ);
  QDataStream ds(&bytes, QIODevice::WriteOnly);
  ds.setByteOrder(QDataStream::LittleEndian);
  ds.setFloatingPointPrecision(QDataStream::SinglePrecision);
  ds << quint32(bands.size());
  for (const auto &b : bands) {
    ds << float(b.zMin) << float(b.zMax) << float(b.height) << float(b.normalized)
       << float(b.color.redF()) << float(b.color.greenF()) << float(b.color.blueF())
       << float(std::abs(hoverZ - float((b.zMin + b.zMax) * 0.5)) < float(b.height) ? 1.0f : 0.0f);
  }
  return bytes;
}

int EditorViewModel::variableLayerHeightEstimatedLayers() const
{
  if (!variableLayerHeightAvailable()) return 0;
  const int idx = m_primarySelectedSourceIndex;
  Slic3r::ModelObject *obj = vlhObject(projectService_, idx);
  if (!obj) return 0;
  const auto params = OWzx::VariableLayerHeightService::makeSlicingParameters(*obj, configViewModel_ ? configViewModel_->mergedConfigValues() : QHash<QString,QVariant>{});
  return OWzx::VariableLayerHeightService::estimateLayerCount(*obj, params);
}

void EditorViewModel::setVariableLayerHeightQuality(float quality)
{
  const float q = std::clamp(quality, 0.0f, 1.0f);
  if (qFuzzyCompare(m_variableLayerHeightQuality, q)) return;
  m_variableLayerHeightQuality = q;
  emit variableLayerHeightChanged();
}

void EditorViewModel::setVariableLayerHeightSmoothRadius(int radius)
{
  const int r = std::clamp(radius, 1, 10);
  if (m_variableLayerHeightSmoothRadius == r) return;
  m_variableLayerHeightSmoothRadius = r;
  emit variableLayerHeightChanged();
}

static void pushVlhUndo(EditorViewModel *self, ProjectService *ps, int idx,
                        const QByteArray &before, const QByteArray &after, const QString &text)
{
  if (self->undoRedoManager()) {
    auto *cmd = new VlhProfileCommand(ps, self, idx, before, after, text);
    self->undoRedoManager()->push(cmd);
  }
}

bool EditorViewModel::applyAdaptiveVariableLayerHeight(float quality)
{
  if (!variableLayerHeightAvailable()) return false;
  const int idx = m_primarySelectedSourceIndex;
  Slic3r::ModelObject *obj = vlhObject(projectService_, idx);
  if (!obj) return false;
  const auto params = OWzx::VariableLayerHeightService::makeSlicingParameters(*obj, configViewModel_ ? configViewModel_->mergedConfigValues() : QHash<QString,QVariant>{});
  if (!params.valid) return false;
  const QByteArray before = captureProfile(obj);
  const float q = quality >= 0.0f ? quality : m_variableLayerHeightQuality;
  if (!OWzx::VariableLayerHeightService::applyAdaptive(*obj, params, q)) return false;
  const QByteArray after = captureProfile(obj);
  invalidateSliceResultsForPlates(projectService_->platesForObjectInstances(idx));
  QMetaObject::invokeMethod(projectService_, "projectChanged");
  pushVlhUndo(this, projectService_, idx, before, after, tr("Adaptive layer height"));
  emit variableLayerHeightChanged();
  emit stateChanged();
  return true;
}

bool EditorViewModel::applySmoothVariableLayerHeight(int radius, bool keepMin)
{
  if (!variableLayerHeightAvailable()) return false;
  const int idx = m_primarySelectedSourceIndex;
  Slic3r::ModelObject *obj = vlhObject(projectService_, idx);
  if (!obj) return false;
  const auto params = OWzx::VariableLayerHeightService::makeSlicingParameters(*obj, configViewModel_ ? configViewModel_->mergedConfigValues() : QHash<QString,QVariant>{});
  if (!params.valid) return false;
  const QByteArray before = captureProfile(obj);
  const int r = radius > 0 ? radius : m_variableLayerHeightSmoothRadius;
  if (!OWzx::VariableLayerHeightService::applySmooth(*obj, params, static_cast<unsigned int>(r), keepMin)) return false;
  const QByteArray after = captureProfile(obj);
  invalidateSliceResultsForPlates(projectService_->platesForObjectInstances(idx));
  QMetaObject::invokeMethod(projectService_, "projectChanged");
  pushVlhUndo(this, projectService_, idx, before, after, tr("Smooth layer height"));
  emit variableLayerHeightChanged();
  emit stateChanged();
  return true;
}

bool EditorViewModel::resetVariableLayerHeight()
{
  if (!variableLayerHeightAvailable()) return false;
  const int idx = m_primarySelectedSourceIndex;
  Slic3r::ModelObject *obj = vlhObject(projectService_, idx);
  if (!obj) return false;
  const QByteArray before = captureProfile(obj);
  OWzx::VariableLayerHeightService::resetProfile(*obj);
  const QByteArray after = captureProfile(obj);
  invalidateSliceResultsForPlates(projectService_->platesForObjectInstances(idx));
  QMetaObject::invokeMethod(projectService_, "projectChanged");
  pushVlhUndo(this, projectService_, idx, before, after, tr("Reset layer height"));
  emit variableLayerHeightChanged();
  emit stateChanged();
  return true;
}

bool EditorViewModel::sculptVariableLayerHeight(double zMm, double radiusMm, double deltaMm, bool commitUndo)
{
  if (!variableLayerHeightAvailable()) return false;
  const int idx = m_primarySelectedSourceIndex;
  Slic3r::ModelObject *obj = vlhObject(projectService_, idx);
  if (!obj) return false;
  const auto params = OWzx::VariableLayerHeightService::makeSlicingParameters(*obj, configViewModel_ ? configViewModel_->mergedConfigValues() : QHash<QString,QVariant>{});
  if (!params.valid) return false;
  if (!m_variableLayerHeightDragActive) {
    m_variableLayerHeightBefore = captureProfile(obj);
    m_variableLayerHeightDragActive = true;
  }
  if (!OWzx::VariableLayerHeightService::sculptAtZ(*obj, params, zMm, radiusMm, deltaMm)) return false;
  invalidateSliceResultsForPlates(projectService_->platesForObjectInstances(idx));
  QMetaObject::invokeMethod(projectService_, "projectChanged");
  if (commitUndo) {
    const QByteArray after = captureProfile(obj);
    if (m_undoManager) {
      auto *cmd = new VlhProfileCommand(projectService_, this, idx, m_variableLayerHeightBefore, after, tr("Edit layer height"));
      m_undoManager->push(cmd);
    }
    m_variableLayerHeightDragActive = false;
    emit sliceInteractionFinished();
    m_variableLayerHeightBefore.clear();
  }
  emit variableLayerHeightChanged();
  if (commitUndo)
    emit stateChanged();
  return true;
}

void EditorViewModel::setVariableLayerHeightHoverZ(double zMm)
{
  if (qFuzzyCompare(m_variableLayerHeightHoverZ, zMm)) return;
  m_variableLayerHeightHoverZ = zMm;
  emit variableLayerHeightHoverChanged();
}
