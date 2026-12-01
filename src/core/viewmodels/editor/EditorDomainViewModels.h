#pragma once

#include <QObject>
#include <QString>
#include <QVariantList>

class EditorViewModel;

namespace OWzx
{

// Orthogonal domain facade for scene selection, object tree, and visibility.
class SceneSelectionViewModel : public QObject
{
  Q_OBJECT
  Q_PROPERTY(bool hasSelection READ hasSelection NOTIFY selectionChanged)
  Q_PROPERTY(int selectedObjectIndex READ selectedObjectIndex NOTIFY selectionChanged)
  Q_PROPERTY(int selectedSourceObjectIndex READ selectedSourceObjectIndex NOTIFY selectionChanged)
  Q_PROPERTY(QVariantList selectedSourceObjectIndices READ selectedSourceObjectIndices NOTIFY selectionChanged)
  Q_PROPERTY(int selectedObjectCount READ selectedObjectCount NOTIFY selectionChanged)
  Q_PROPERTY(int selectedVolumeIndex READ selectedVolumeIndex NOTIFY selectionChanged)
  Q_PROPERTY(int objectCount READ objectCount NOTIFY sceneTopologyChanged)
  Q_PROPERTY(int modelCount READ modelCount NOTIFY sceneTopologyChanged)

public:
  explicit SceneSelectionViewModel(EditorViewModel *editor, QObject *parent = nullptr);

  bool hasSelection() const;
  int selectedObjectIndex() const;
  int selectedSourceObjectIndex() const;
  QVariantList selectedSourceObjectIndices() const;
  int selectedObjectCount() const;
  int selectedVolumeIndex() const;
  int objectCount() const;
  int modelCount() const;

  Q_INVOKABLE bool selectSourceObject(int sourceIndex);
  Q_INVOKABLE void toggleSourceObjectSelection(int sourceIndex);
  Q_INVOKABLE void clearObjectSelection();
  Q_INVOKABLE void deleteSelectedObjects();
  Q_INVOKABLE void duplicateSelectedObjects();

signals:
  void selectionChanged();
  void sceneTopologyChanged();

private:
  EditorViewModel *m_editor = nullptr;
};

// Orthogonal domain facade for transform gizmos (move, rotate, scale, cut, flatten).
class TransformGizmoViewModel : public QObject
{
  Q_OBJECT
  Q_PROPERTY(float objectPosX READ objectPosX NOTIFY transformChanged)
  Q_PROPERTY(float objectPosY READ objectPosY NOTIFY transformChanged)
  Q_PROPERTY(float objectPosZ READ objectPosZ NOTIFY transformChanged)
  Q_PROPERTY(float objectRotX READ objectRotX NOTIFY transformChanged)
  Q_PROPERTY(float objectRotY READ objectRotY NOTIFY transformChanged)
  Q_PROPERTY(float objectRotZ READ objectRotZ NOTIFY transformChanged)
  Q_PROPERTY(float objectScaleX READ objectScaleX NOTIFY transformChanged)
  Q_PROPERTY(float objectScaleY READ objectScaleY NOTIFY transformChanged)
  Q_PROPERTY(float objectScaleZ READ objectScaleZ NOTIFY transformChanged)
  Q_PROPERTY(bool uniformScale READ uniformScale WRITE setUniformScale NOTIFY transformChanged)
  Q_PROPERTY(int cutAxis READ cutAxis WRITE setCutAxis NOTIFY cutToolChanged)
  Q_PROPERTY(double cutPosition READ cutPosition WRITE setCutPosition NOTIFY cutToolChanged)

public:
  explicit TransformGizmoViewModel(EditorViewModel *editor, QObject *parent = nullptr);

  float objectPosX() const;
  float objectPosY() const;
  float objectPosZ() const;
  float objectRotX() const;
  float objectRotY() const;
  float objectRotZ() const;
  float objectScaleX() const;
  float objectScaleY() const;
  float objectScaleZ() const;
  bool uniformScale() const;
  void setUniformScale(bool value);
  int cutAxis() const;
  void setCutAxis(int axis);
  double cutPosition() const;
  void setCutPosition(double pos);

  Q_INVOKABLE void centerSelectedObjects();
  Q_INVOKABLE bool dropSelectedObjectsToBed();
  Q_INVOKABLE void cutSelected(int axis, double position);

signals:
  void transformChanged();
  void cutToolChanged();

private:
  EditorViewModel *m_editor = nullptr;
};

// Orthogonal domain facade for multi-plate layout, bed geometry, and plate CRUD.
class PlateViewModel : public QObject
{
  Q_OBJECT
  Q_PROPERTY(int plateCount READ plateCount NOTIFY plateChanged)
  Q_PROPERTY(int currentPlateIndex READ currentPlateIndex WRITE setCurrentPlateIndex NOTIFY plateChanged)
  Q_PROPERTY(float bedWidth READ bedWidth NOTIFY bedConfigChanged)
  Q_PROPERTY(float bedDepth READ bedDepth NOTIFY bedConfigChanged)
  Q_PROPERTY(int bedShapeType READ bedShapeType NOTIFY bedConfigChanged)
  Q_PROPERTY(QVariantList activePlateObjectIndices READ activePlateObjectIndices NOTIFY plateChanged)
  Q_PROPERTY(QVariantList plateIconStates READ plateIconStates NOTIFY plateChanged)

public:
  explicit PlateViewModel(EditorViewModel *editor, QObject *parent = nullptr);

  int plateCount() const;
  int currentPlateIndex() const;
  void setCurrentPlateIndex(int index);
  float bedWidth() const;
  float bedDepth() const;
  int bedShapeType() const;
  QVariantList activePlateObjectIndices() const;
  QVariantList plateIconStates() const;

  Q_INVOKABLE bool addPlate();
  Q_INVOKABLE bool deletePlate(int plateIndex);
  Q_INVOKABLE bool arrangePlate(int plateIndex);
  Q_INVOKABLE void arrangeAllObjects();

signals:
  void plateChanged();
  void bedConfigChanged();

private:
  EditorViewModel *m_editor = nullptr;
};

// Orthogonal domain facade for mesh editing tools (paint, hollow, measure, emboss, boolean, simplify).
class MeshToolViewModel : public QObject
{
  Q_OBJECT
  Q_PROPERTY(int activePaintKind READ activePaintKind WRITE setActivePaintKind NOTIFY paintDataChanged)
  Q_PROPERTY(float supportPaintCursorRadius READ supportPaintCursorRadius WRITE setSupportPaintCursorRadius NOTIFY paintDataChanged)
  Q_PROPERTY(int measureSelectionMode READ measureSelectionMode WRITE setMeasureSelectionMode NOTIFY measureToolChanged)
  Q_PROPERTY(QString embossText READ embossText WRITE setEmbossText NOTIFY embossToolChanged)
  Q_PROPERTY(int booleanOperation READ booleanOperation WRITE setBooleanOperation NOTIFY meshToolChanged)

public:
  explicit MeshToolViewModel(EditorViewModel *editor, QObject *parent = nullptr);

  int activePaintKind() const;
  void setActivePaintKind(int kind);
  float supportPaintCursorRadius() const;
  void setSupportPaintCursorRadius(float radius);
  int measureSelectionMode() const;
  void setMeasureSelectionMode(int mode);
  QString embossText() const;
  void setEmbossText(const QString &text);
  int booleanOperation() const;
  void setBooleanOperation(int op);

  Q_INVOKABLE bool fixMeshSelected();
  Q_INVOKABLE bool simplifySelected();
  Q_INVOKABLE bool embossSelected();

signals:
  void paintDataChanged();
  void measureToolChanged();
  void embossToolChanged();
  void meshToolChanged();

private:
  EditorViewModel *m_editor = nullptr;
};

} // namespace OWzx
