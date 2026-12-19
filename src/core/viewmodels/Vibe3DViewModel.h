#pragma once
#include "core/ai/NativeAiAgentRuntime.h"
#include "core/services/VibePartEdit.h"

class SliceService;
namespace OWzx {
class CadParametricService;

class Vibe3DViewModel final : public QObject {
  Q_OBJECT
  Q_PROPERTY(QStringList parts READ parts NOTIFY changed)
  Q_PROPERTY(int index READ index NOTIFY changed)
  Q_PROPERTY(QStringList focusViews READ focusViews NOTIFY changed)
  Q_PROPERTY(bool canReplace READ canReplace NOTIFY changed)
  Q_PROPERTY(int selectedFaces READ selectedFaces NOTIFY changed)
  Q_PROPERTY(QString overlay READ overlay NOTIFY changed)
  Q_PROPERTY(bool hasContact READ hasContact NOTIFY changed)
  Q_PROPERTY(bool busy READ busy NOTIFY changed)
  Q_PROPERTY(bool ready READ ready NOTIFY changed)
  Q_PROPERTY(QString error READ error NOTIFY changed)
  Q_PROPERTY(QString model READ model NOTIFY changed)
  Q_PROPERTY(QString size READ size NOTIFY changed)
  Q_PROPERTY(QString candidate READ candidate NOTIFY changed)
public:
  Vibe3DViewModel(ProjectService *, EditorViewModel *, SliceService *, CadParametricService *, QObject *);
  void configure(NativeAiAgentRuntime::Config config);
  QStringList parts() const { return names_; }
  QStringList focusViews() const { return focusViews_; }
  int index() const { return index_; }
  bool canReplace() const { return !target_.others.empty(); }
  int selectedFaces() const { return mask_.faceCount; }
  QString overlay() const { return mask_.overlay; }
  Q_INVOKABLE void lasso(int view, const QVariantList &points);
  Q_INVOKABLE void clearMask();
  Q_INVOKABLE void sculpt(int mode, double mm);
  bool hasContact() const { return contact_.volume > 0; }
  bool busy() const { return busy_; }
  bool ready() const { return bool(preview_.replacement); }
  QString error() const { return error_; }
  QString model() const { return model_; }
  QString size() const { return target_.selected.mesh ? target_.dimensions() : QString(); }
  QString candidate() const { return preview_.name; }
  Q_INVOKABLE void open();
  Q_INVOKABLE void select(int index);
  Q_INVOKABLE void cancel();
  Q_INVOKABLE void close();
  Q_INVOKABLE void generate(const QString &description, int fit);
  Q_INVOKABLE void load(const QUrl &file, int fit);
  Q_INVOKABLE QString image(int view, bool after) const;
  Q_INVOKABLE bool apply();
signals:
  void changed();
  void requested();
private:
  bool current() const;
  bool editableSelection() const;
  int sourceObject_ = -1;
  int sourceVolume_ = -1;
  quint64 sourceId_ = 0;
  void fail(const QString &error);
  void render(const QString &file, const QString &name, Fit fit);
  void build();
  void runPreview(std::function<PartPreview()> worker);
  NativeAiAgentRuntime::Config config_;
  bool sculptRequest_ = false;
  ProjectService *project_;
  EditorViewModel *editor_;
  SliceService *slice_;
  CadParametricService *cad_;
  NativeAiAgentRuntime *runtime_;
  QStringList names_, focusViews_;
  quint64 selectionTicket_ = 0;
  QList<int> volumes_;
  PartTarget target_;
  PartPreview preview_;
  Contact contact_;
  QVector<SurfaceView> maps_;
  SurfaceMask mask_;
  Fit generationFit_ = Fit::Center;
  int index_ = -1;
  quint64 generation_ = 0;
  bool busy_ = false;
  QString model_, error_, response_;
};
}
