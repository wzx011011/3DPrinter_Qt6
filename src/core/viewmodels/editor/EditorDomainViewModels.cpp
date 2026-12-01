#include "core/viewmodels/editor/EditorDomainViewModels.h"
#include "core/viewmodels/EditorViewModel.h"

namespace OWzx
{

SceneSelectionViewModel::SceneSelectionViewModel(EditorViewModel *editor, QObject *parent)
    : QObject(parent)
    , m_editor(editor)
{
  if (m_editor) {
    connect(m_editor, &EditorViewModel::selectionChanged,
            this, &SceneSelectionViewModel::selectionChanged);
    connect(m_editor, &EditorViewModel::sceneTopologyChanged,
            this, &SceneSelectionViewModel::sceneTopologyChanged);
  }
}

bool SceneSelectionViewModel::hasSelection() const { return m_editor && m_editor->hasSelection(); }
int SceneSelectionViewModel::selectedObjectIndex() const { return m_editor ? m_editor->selectedObjectIndex() : -1; }
int SceneSelectionViewModel::selectedSourceObjectIndex() const { return m_editor ? m_editor->selectedSourceObjectIndex() : -1; }
QVariantList SceneSelectionViewModel::selectedSourceObjectIndices() const { return m_editor ? m_editor->selectedSourceObjectIndices() : QVariantList{}; }
int SceneSelectionViewModel::selectedObjectCount() const { return m_editor ? m_editor->selectedObjectCount() : 0; }
int SceneSelectionViewModel::selectedVolumeIndex() const { return m_editor ? m_editor->selectedVolumeIndex() : -1; }
int SceneSelectionViewModel::objectCount() const { return m_editor ? m_editor->objectCount() : 0; }
int SceneSelectionViewModel::modelCount() const { return m_editor ? m_editor->modelCount() : 0; }

bool SceneSelectionViewModel::selectSourceObject(int sourceIndex) { return m_editor && m_editor->selectSourceObject(sourceIndex); }
void SceneSelectionViewModel::toggleSourceObjectSelection(int sourceIndex) { if (m_editor) m_editor->toggleSourceObjectSelection(sourceIndex); }
void SceneSelectionViewModel::clearObjectSelection() { if (m_editor) m_editor->clearObjectSelection(); }
void SceneSelectionViewModel::deleteSelectedObjects() { if (m_editor) m_editor->deleteSelectedObjects(); }
void SceneSelectionViewModel::duplicateSelectedObjects() { if (m_editor) m_editor->duplicateSelectedObjects(); }

TransformGizmoViewModel::TransformGizmoViewModel(EditorViewModel *editor, QObject *parent)
    : QObject(parent)
    , m_editor(editor)
{
  if (m_editor) {
    connect(m_editor, &EditorViewModel::transformChanged,
            this, &TransformGizmoViewModel::transformChanged);
    connect(m_editor, &EditorViewModel::cutToolChanged,
            this, &TransformGizmoViewModel::cutToolChanged);
  }
}

float TransformGizmoViewModel::objectPosX() const { return m_editor ? m_editor->objectPosX() : 0.f; }
float TransformGizmoViewModel::objectPosY() const { return m_editor ? m_editor->objectPosY() : 0.f; }
float TransformGizmoViewModel::objectPosZ() const { return m_editor ? m_editor->objectPosZ() : 0.f; }
float TransformGizmoViewModel::objectRotX() const { return m_editor ? m_editor->objectRotX() : 0.f; }
float TransformGizmoViewModel::objectRotY() const { return m_editor ? m_editor->objectRotY() : 0.f; }
float TransformGizmoViewModel::objectRotZ() const { return m_editor ? m_editor->objectRotZ() : 0.f; }
float TransformGizmoViewModel::objectScaleX() const { return m_editor ? m_editor->objectScaleX() : 100.f; }
float TransformGizmoViewModel::objectScaleY() const { return m_editor ? m_editor->objectScaleY() : 100.f; }
float TransformGizmoViewModel::objectScaleZ() const { return m_editor ? m_editor->objectScaleZ() : 100.f; }
bool TransformGizmoViewModel::uniformScale() const { return m_editor ? m_editor->uniformScale() : true; }
void TransformGizmoViewModel::setUniformScale(bool value) { if (m_editor) m_editor->setUniformScale(value); }
int TransformGizmoViewModel::cutAxis() const { return m_editor ? m_editor->cutAxis() : 2; }
void TransformGizmoViewModel::setCutAxis(int axis) { if (m_editor) m_editor->setCutAxis(axis); }
double TransformGizmoViewModel::cutPosition() const { return m_editor ? m_editor->cutPosition() : 0.0; }
void TransformGizmoViewModel::setCutPosition(double pos) { if (m_editor) m_editor->setCutPosition(pos); }

void TransformGizmoViewModel::centerSelectedObjects() { if (m_editor) m_editor->centerSelectedObjects(); }
bool TransformGizmoViewModel::dropSelectedObjectsToBed() { return m_editor && m_editor->dropSelectedObjectsToBed(); }
void TransformGizmoViewModel::cutSelected(int axis, double position) { if (m_editor) m_editor->cutSelected(axis, position); }

PlateViewModel::PlateViewModel(EditorViewModel *editor, QObject *parent)
    : QObject(parent)
    , m_editor(editor)
{
  if (m_editor) {
    connect(m_editor, &EditorViewModel::plateChanged,
            this, &PlateViewModel::plateChanged);
    connect(m_editor, &EditorViewModel::bedShapeChanged,
            this, &PlateViewModel::bedConfigChanged);
  }
}

int PlateViewModel::plateCount() const { return m_editor ? m_editor->plateCount() : 0; }
int PlateViewModel::currentPlateIndex() const { return m_editor ? m_editor->currentPlateIndex() : 0; }
void PlateViewModel::setCurrentPlateIndex(int index) { if (m_editor) m_editor->setCurrentPlateIndex(index); }
float PlateViewModel::bedWidth() const { return m_editor ? m_editor->bedWidth() : 220.f; }
float PlateViewModel::bedDepth() const { return m_editor ? m_editor->bedDepth() : 220.f; }
int PlateViewModel::bedShapeType() const { return m_editor ? m_editor->bedShapeType() : 0; }
QVariantList PlateViewModel::activePlateObjectIndices() const { return m_editor ? m_editor->activePlateObjectIndices() : QVariantList{}; }
QVariantList PlateViewModel::plateIconStates() const { return m_editor ? m_editor->plateIconStates() : QVariantList{}; }

bool PlateViewModel::addPlate() { return m_editor && m_editor->addPlate(); }
bool PlateViewModel::deletePlate(int plateIndex) { return m_editor && m_editor->deletePlate(plateIndex); }
bool PlateViewModel::arrangePlate(int plateIndex) { return m_editor && m_editor->arrangePlate(plateIndex); }
void PlateViewModel::arrangeAllObjects() { if (m_editor) m_editor->arrangeAllObjects(); }

MeshToolViewModel::MeshToolViewModel(EditorViewModel *editor, QObject *parent)
    : QObject(parent)
    , m_editor(editor)
{
  if (m_editor) {
    connect(m_editor, &EditorViewModel::paintDataChanged,
            this, &MeshToolViewModel::paintDataChanged);
    connect(m_editor, &EditorViewModel::measureReadoutChanged,
            this, &MeshToolViewModel::measureToolChanged);
    connect(m_editor, &EditorViewModel::embossRunningChanged,
            this, &MeshToolViewModel::embossToolChanged);
    connect(m_editor, &EditorViewModel::meshToolChanged,
            this, &MeshToolViewModel::meshToolChanged);
  }
}

int MeshToolViewModel::activePaintKind() const { return m_editor ? m_editor->activePaintKind() : 0; }
void MeshToolViewModel::setActivePaintKind(int kind) { if (m_editor) m_editor->setActivePaintKind(kind); }
float MeshToolViewModel::supportPaintCursorRadius() const { return m_editor ? m_editor->supportPaintCursorRadius() : 2.f; }
void MeshToolViewModel::setSupportPaintCursorRadius(float radius) { if (m_editor) m_editor->setSupportPaintCursorRadius(radius); }
int MeshToolViewModel::measureSelectionMode() const { return m_editor ? m_editor->measureSelectionMode() : 0; }
void MeshToolViewModel::setMeasureSelectionMode(int mode) { if (m_editor) m_editor->setMeasureSelectionMode(mode); }
QString MeshToolViewModel::embossText() const { return m_editor ? m_editor->embossText() : QString{}; }
void MeshToolViewModel::setEmbossText(const QString &text) { if (m_editor) m_editor->setEmbossText(text); }
int MeshToolViewModel::booleanOperation() const { return m_editor ? m_editor->booleanOperation() : 0; }
void MeshToolViewModel::setBooleanOperation(int op) { if (m_editor) m_editor->setBooleanOperation(op); }

bool MeshToolViewModel::fixMeshSelected() { return m_editor && m_editor->fixMeshSelected(); }
bool MeshToolViewModel::simplifySelected() { return m_editor && m_editor->simplifySelected(); }
bool MeshToolViewModel::embossSelected() { return m_editor && m_editor->embossSelected(); }

} // namespace OWzx
