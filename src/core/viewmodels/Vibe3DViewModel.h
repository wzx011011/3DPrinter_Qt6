#pragma once
#include <atomic>
#include <optional>
#include "core/ai/NativeAiAgentRuntime.h"
#include "core/services/VibeSegmentation.h"

class SliceService;
namespace OWzx {
class LocalAiViewModel;
class CadParametricService;

class Vibe3DViewModel final : public QObject {
  Q_OBJECT
  Q_PROPERTY(QStringList parts READ parts NOTIFY changed)
  Q_PROPERTY(int index READ index NOTIFY changed)
  Q_PROPERTY(QStringList focusViews READ focusViews NOTIFY changed)
  Q_PROPERTY(int viewCount READ viewCount NOTIFY viewCountChanged)
  Q_PROPERTY(bool canReplace READ canReplace NOTIFY changed)
  Q_PROPERTY(int selectedFaces READ selectedFaces NOTIFY changed)
  Q_PROPERTY(QString overlay READ overlay NOTIFY changed)
  Q_PROPERTY(bool hasContact READ hasContact NOTIFY changed)
  Q_PROPERTY(bool busy READ busy NOTIFY changed)
  Q_PROPERTY(bool ready READ ready NOTIFY changed)
  Q_PROPERTY(QString error READ error NOTIFY changed)
  Q_PROPERTY(QString model READ model NOTIFY changed)
  Q_PROPERTY(bool supportsViews READ supportsViews NOTIFY changed)
  Q_PROPERTY(bool supportsMax READ supportsMax NOTIFY changed)
  Q_PROPERTY(bool maxReasoning READ maxReasoning WRITE setMaxReasoning NOTIFY changed)
  Q_PROPERTY(bool surfaceReady READ surfaceReady NOTIFY changed)
  Q_PROPERTY(bool repairedSurface READ repairedSurface NOTIFY changed)
  Q_PROPERTY(QString size READ size NOTIFY changed)
  Q_PROPERTY(QString candidate READ candidate NOTIFY changed)
  Q_PROPERTY(double orbitYaw READ orbitYaw NOTIFY surfaceFrameChanged)
  Q_PROPERTY(double orbitPitch READ orbitPitch NOTIFY surfaceFrameChanged)
  Q_PROPERTY(quint64 candidateSerial READ candidateSerial NOTIFY changed)
  Q_PROPERTY(bool orbiting READ orbiting NOTIFY orbitingChanged)
  Q_PROPERTY(int maskView READ maskView NOTIFY changed)
  Q_PROPERTY(QStringList history READ history NOTIFY changed)
  Q_PROPERTY(int historyIndex READ historyIndex NOTIFY changed)
  Q_PROPERTY(int candidateMode READ candidateMode NOTIFY changed)
  Q_PROPERTY(int candidateFit READ candidateFit NOTIFY changed)
  Q_PROPERTY(QString reviewNote READ reviewNote NOTIFY changed)
  Q_PROPERTY(bool semanticSelected READ semanticSelected NOTIFY changed)
  Q_PROPERTY(QList<QPointF> posePins READ posePins NOTIFY changed)
  Q_PROPERTY(int poseView READ poseView NOTIFY changed)
  Q_PROPERTY(double poseDepth READ poseDepth NOTIFY poseDepthsChanged)
  Q_PROPERTY(double secondPoseDepth READ secondPoseDepth NOTIFY poseDepthsChanged)
  Q_PROPERTY(bool separatePoseDepths READ separatePoseDepths NOTIFY poseDepthsChanged)
  Q_PROPERTY(QString reviewProgress READ reviewProgress NOTIFY changed)
  Q_PROPERTY(bool canReview READ canReview NOTIFY changed)
  Q_PROPERTY(bool reconstructionAvailable READ reconstructionAvailable NOTIFY reconstructionChanged)
public:
  Vibe3DViewModel(ProjectService *, EditorViewModel *, SliceService *, CadParametricService *, QObject *);
  ~Vibe3DViewModel() override;
  void setEngineSetup(LocalAiViewModel *setup);
  void configure(NativeAiAgentRuntime::Config config);
  QStringList parts() const { return names_; }
  QStringList focusViews() const;
  int viewCount() const { return focusImages_.size(); }
  QImage surfaceImage(int view) const;
  int index() const { return index_; }
  bool canReplace() const { return !target_.others.empty(); }
  int selectedFaces() const { return mask_.faceCount; }
  QString overlay() const { return mask_.overlay; }
  Q_INVOKABLE void lasso(int view, const QVariantList &points);
  Q_INVOKABLE void clearMask();
  Q_INVOKABLE QString semanticOverlay(int view) const;
  Q_INVOKABLE void sculpt(int mode, double mm);
  bool hasContact() const { return contact_.volume > 0; }
  bool busy() const { return busy_; }
  bool ready() const { return active_ >= 0; }
  QString error() const { return error_; }
  QString model() const;
  bool supportsMax() const;
  bool maxReasoning() const { return maxReasoning_; }
  void setMaxReasoning(bool enabled);
  bool surfaceReady() const { return bool(editMesh_); }
  bool repairedSurface() const { return editMesh_ && editMesh_ != target_.selected.mesh; }
  QString size() const { return target_.selected.mesh ? target_.dimensions() : QString(); }
  QString candidate() const { return currentDraft().preview.name; }
  Q_PROPERTY(QString chatMode READ chatMode NOTIFY requested)
  Q_PROPERTY(QString chatPrompt READ chatPrompt NOTIFY requested)
  QString chatMode() const { return chatMode_; }
  QString chatPrompt() const { return chatPrompt_; }
  bool openFromChat(const QString &mode, const QString &prompt);
  Q_INVOKABLE void open();
  Q_INVOKABLE void orbit(double yaw, double pitch);
  Q_INVOKABLE void cancelOrbit();
  Q_INVOKABLE void recall(int index);
  Q_INVOKABLE void generateWithContext(const QString &description, int fit, bool shareViews, bool segment = false);
  Q_INVOKABLE void identifySegment(const QString &description, bool shareViews);
  Q_INVOKABLE void suggestPose(const QString &description, bool shareViews, int view);
  Q_INVOKABLE void setPosePin(int view, int index, QPointF position);
  Q_INVOKABLE void removePosePin();
  Q_INVOKABLE void setPoseDepth(double depth, int arm = 0);
  Q_INVOKABLE void previewPose();
  Q_INVOKABLE void autoReview(bool shareViews, int rounds = 3);
  bool semanticSelected() const { return bool(semantic_); }
  QList<QPointF> posePins() const { return pose_.pins; }
  int poseView() const { return pose_.view; }
  double poseDepth() const { return pose_.depth; }
  double secondPoseDepth() const { return pose_.depthForArm(1); }
  bool separatePoseDepths() const { return pose_.secondDepth.has_value(); }
  QString reviewProgress() const;
  Q_INVOKABLE void reviewAndRevise(bool shareViews);
  Q_INVOKABLE void loadSegment(const QUrl &file, int fit);
  Q_INVOKABLE void reconstruct(const QUrl &file, int fit, bool segment);
  bool reconstructionAvailable() const;
  double orbitYaw() const { return orbitGoal_.x(); }
  double orbitPitch() const { return orbitGoal_.y(); }
  quint64 candidateSerial() const { return currentDraft().serial; }
  bool orbiting() const { return orbiting_; }
  int maskView() const { return mask_.view; }
  QStringList history() const;
  int historyIndex() const { return active_; }
  int candidateMode() const { return currentDraft().mode; }
  int candidateFit() const { return int(currentDraft().fit); }
  QString reviewNote() const { return currentDraft().review; }
  bool supportsViews() const { return !config_.localOllama; }
  bool canReview() const { return supportsViews() && ready() && !busy_ && !model_.isEmpty() && !currentDraft().intent.isEmpty(); }
  Q_INVOKABLE void select(int index);
  Q_INVOKABLE void cancel();
  Q_INVOKABLE void close();
  Q_INVOKABLE void generate(const QString &description, int fit);
  Q_INVOKABLE void load(const QUrl &file, int fit);
  Q_INVOKABLE QString image(int view, bool after) const;
  Q_INVOKABLE bool apply();
signals:
  void changed();
  void surfaceFrameChanged();
  void orbitingChanged();
  void viewCountChanged();
  void poseDepthsChanged();
  void reconstructionChanged();
  void requested();
  void configurationChanged();
private:
  QString chatMode_, chatPrompt_;
  bool sessionOpen_ = false;
  void beginEditor();
  QPointer<LocalAiViewModel> setup_;
  void withEngine(const QString &engine, std::function<void()> resume);
  bool current() const;
  bool editableSelection() const;
  int sourceObject_ = -1;
  int sourceVolume_ = -1;
  quint64 sourceId_ = 0;
  void fail(const QString &error);
  void render(const QString &file, const QString &name, Fit fit);
  void build();
  void runPreview(std::function<PartPreview()> worker);
  std::shared_ptr<std::atomic_bool> cancelToken_;
  NativeAiAgentRuntime::Config config_;
  // A draft owns immutable buffers. Only Apply may cross the project boundary.
  struct PoseInput {
    QList<QPointF> pins;
    int view = -1;
    double depth = 0;
    // Manual pins share one depth. A two-arm proposal owns both values,
    // even if the user later moves the sliders to the same position.
    std::optional<double> secondDepth;
    double depthForArm(int arm) const { return arm == 0 ? depth : secondDepth.value_or(depth); }
    QString intent;
  };
  PoseInput pose_;
  std::shared_ptr<const SemanticSegment> semantic_;
  void resetGuidance();
  void finishIdentification(const QJsonObject &);
  void finishPose(const QJsonObject &);
  void requestPose();
  void runPose();
  struct Draft {
    PoseInput pose;
    std::shared_ptr<const SemanticSegment> semantic;
    PartPreview preview;
    SurfaceMask mask;
    SurfaceView orbitMap;
    QPointF orbitAngles;
    QString orbitImage;
    QImage orbitFrame;
    QString intent, review;
    int mode = 0; // sculpt / part / segment / pose / target identification
    Fit fit = Fit::Center;
    SegmentPlacement segment;
    quint64 serial = 0;
  };
  const Draft &currentDraft() const { return active_ >= 0 ? drafts_.at(active_) : pending_; }
  void beginDraft(int mode, Fit fit);
  void requestDesign(bool shareViews);
  struct ReviewSession;
  std::shared_ptr<ReviewSession> review_;
  void startReview(int rounds);
  void sendReview();
  void continueReview();
  void finishReview();
  void endReview(const QString &reason = {});
  void trimHistory();
  void submit(const NativeAiAgentRuntime::Config &, const QString &,
              const QList<NativeAiAgentRuntime::VisualAttachment> &, bool visual);
  void runSculpt(int mode, double amount);
  void localPart(const QUrl &, int fit, bool segment, bool neural);
  void nextOrbit();
  void setOrbiting(bool active);
  void ensureOrbitPngEncoded() const;
  QList<Draft> drafts_;
  Draft pending_;
  int active_ = -1;
  quint64 serial_ = 0;
  bool reviewing_ = false;
  bool orbiting_ = false;
  quint64 orbitTicket_ = 0;
  QPointF orbitGoal_;
  ProjectService *project_;
  EditorViewModel *editor_;
  SliceService *slice_;
  CadParametricService *cad_;
  NativeAiAgentRuntime *runtime_;
  QStringList names_;
  mutable QStringList focusViews_;
  QVector<QImage> focusImages_;
  std::shared_ptr<const OrbitScene> orbitScene_;
  // Expiring the selection stops queued focus work between geometry stages.
  struct Selection {};
  std::shared_ptr<Selection> selection_;
  QList<int> volumes_;
  PartTarget target_; // Original identity for invalidation, commit and undo.
  PartMesh editMesh_; // Immutable working surface for local edits only.
  PartTarget editTarget() const;
  bool requireSurface();
  bool maxReasoning_ = false;
  Contact contact_;
  QVector<SurfaceView> maps_;
  SurfaceMask mask_;
  int index_ = -1;
  quint64 generation_ = 0;
  bool busy_ = false;
  QString model_, error_, response_;
};
}
