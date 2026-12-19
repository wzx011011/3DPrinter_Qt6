#pragma once
#include "core/services/CalibrationMaterial.h"
#include "core/services/CalibrationSliceOverlay.h"
#include <QObject>
#include <QString>
#include <QStringList>
#include <QMap>
#include <QList>
#include <functional>

class QTimer;
class SliceService;
class ProjectService;

// Calibration step in a wizard flow
struct CalibrationStep
{
    QString id;          // e.g. "start", "preset", "cali", "coarse_save", "fine_cali", "fine_save", "save"
    QString title;       // Display title
    QString description; // Guidance text shown on this step
};

// One upstream dialog parameter (an editable sweep input) or one result
// field (a value read from the printed part in the save step). The unit of
// the cornering result field is resolved by the view model from the printer
// dialect (mm vs mm/s), so the stored unit may stay empty.
struct CalibrationField
{
    QString id;             // unified storage id (see CalibrationService::calibParam)
    QString label;          // upstream dialog label
    QString unit;           // "Hz" / "" ; cornering resolved by the view model
    double  defaultValue = 0.0;
    int     decimals = 2;
};

// A calibration type (e.g. Flow Dynamics, Bed Leveling)
struct CalibrationType
{
    QString     id;           // e.g. "flow_dynamics", "bed_leveling"
    QString     name;         // Display name
    QString     icon;         // Icon character
    QString     category;     // "slice" or "hardware"
    QString     description;  // Short description
    QString     longDesc;     // Detailed guidance
    QString     previewLabel; // Preview area label
    QList<CalibrationStep> steps;
    bool        implemented = false;
    bool        startable = false;
    QString     unavailableReason;
    int         calibMode = 0;
    // F4a: load-only entries (Tolerance Test) bring in the bundled model
    // without dispatching a calib slice.
    QString     handyModelId;
    double      calibStart = 0.0;
    double      calibEnd = 0.0;
    double      calibStep = 0.0;
    bool        printNumbers = false;
    QString     patternSpeeds;
    QString     patternAccelerations;
    // Input-shaping sweep fields forwarded to SliceService::setCalibParams
    // (upstream Calib_Params::freqStartX/Y, freqEndX/Y, shaper_type).
    double      freqStartX = 0.0;
    double      freqEndX = 0.0;
    double      freqStartY = 0.0;
    double      freqEndY = 0.0;
    QString     shaperType;
    // Upstream Calib_Params::test_model (RadioGroup selection, 0-based).
    bool        nozzleBasedResize = true;
    int         testModel = 0;
    // WP2/WP3: dialog parameter + save-step result metadata (calib_dlg.cpp).
    // Empty paramFields/resultFields = the legacy start/end/step-only modes.
    QList<CalibrationField> paramFields;
    QList<CalibrationField> resultFields;
    bool        writesPrinterPreset = false;
    QStringList testModelLabels;   // RadioGroup labels, index = test_model value
};

// Status of a calibration type
enum class CalibrationStatus : int
{
    NotStarted  = 0,
    InProgress  = 1,
    Completed   = 2,
    Failed      = 3
};

// Calibration history entry aligned with upstream FlowCalibHeaderView.
struct CalibrationHistoryContext
{
    QString filamentId;
    bool projectFilament = false;
    float nozzleDiameter = 0.4f;
    void setNozzleDiameter(const QVariant &raw);
};

struct CalibrationHistoryEntry
{
    QString typeId;
    bool userReading = false;
    QString name;           // Calibration type name
    QString filamentId;     // Filament preset identifier
    bool projectFilament = false;
    float kValue;           // K-value (Pressure Advance); 0 for non-PA results
    float flowRate;         // Flow ratio result; 0 when not a Flow Rate result
    float nozzleDiameter;   // Nozzle diameter used
    QString timestamp;      // ISO timestamp
    // Legacy histories tagged the last PA sweep command as a readback.
    bool hasRealReadback = false;
    QString notes;          // Status/manual-interpretation text (no fabricated K)
};

// Mock calibration service - simulates calibration wizard flow
// Upstream reference: CalibrationPanel + CalibrationWizard + CalibrationDialog
// Replace with real CalibrationService when device communication is integrated
class CalibrationService final : public QObject
{
    Q_OBJECT
    Q_PROPERTY(int progress READ progress NOTIFY progressChanged)
    Q_PROPERTY(bool isRunning READ isRunning NOTIFY isRunningChanged)
    Q_PROPERTY(int currentStepIndex READ currentStepIndex NOTIFY stepChanged)

public:
    explicit CalibrationService(QObject *parent = nullptr);
    ~CalibrationService() override;

    /// Inject SliceService for real calibration slices.
    /// It sets calib_params and runs the slice/export pipeline for PA, Flow Rate, and Temp Tower.
    void setSliceService(SliceService *slice);
    /// Phase 197: inject ProjectService so the four tower modes
    /// (TempTower/Vol_speed/VFA/Retraction) can load a dedicated tower model
    /// from the bundled qrc:/qml/assets/calib/ resources onto the current plate
    /// before slicing -- mirroring upstream Plater::calib_temp/vol_speed/VFA/
    /// retraction (Plater.cpp:9797+), which call add_model() with
    /// resources/calib/<mode>/<tower>.stl. Optional: when null, the tower modes
    /// fall back to the legacy cloneCurrentPlateModel() geometry path.
    void setProjectService(ProjectService *project);
    using ModelImporter = std::function<bool(const QString &)>;
    void setModelImporter(ModelImporter importer) { m_modelImporter = std::move(importer); }

    // Calibration type list
    void retranslateCatalog();
    Q_INVOKABLE int calibTypeCount() const;
    Q_INVOKABLE QString calibTypeId(int index) const;
    Q_INVOKABLE QString calibTypeName(int index) const;
    Q_INVOKABLE QString calibTypeIcon(int index) const;
    Q_INVOKABLE QString calibTypeCategory(int index) const;
    Q_INVOKABLE QString calibTypeDesc(int index) const;
    Q_INVOKABLE QString calibTypeLongDesc(int index) const;
    Q_INVOKABLE QString calibTypePreviewLabel(int index) const;
    Q_INVOKABLE int calibTypeIndexById(const QString &id) const;
    /// v5.16 (CIRC-02): upstream CalibMode value this type dispatches to
    /// SliceService (symbolic constant, never a hardcoded int). -1 if absent.
    Q_INVOKABLE int calibTypeMode(int index) const;
    Q_INVOKABLE bool calibTypeImplemented(int index) const;
    Q_INVOKABLE bool calibTypeStartable(int index) const;
    Q_INVOKABLE QString calibTypeUnavailableReason(int index) const;

    // Steps for a given calibration type
    Q_INVOKABLE int stepCount(int typeIndex) const;
    Q_INVOKABLE QString stepId(int typeIndex, int stepIndex) const;
    Q_INVOKABLE QString stepTitle(int typeIndex, int stepIndex) const;
    Q_INVOKABLE QString stepDesc(int typeIndex, int stepIndex) const;
    /// Step state: 0=pending, 1=active, 2=completed, aligned with upstream StepCtrl.
    Q_INVOKABLE int stepState(int typeIndex, int stepIndex) const;

    // Status of a calibration type
    Q_INVOKABLE int calibStatus(int typeIndex) const;

    // Phase 125 (CALIB-02): per-mode default range readback + user override.
    // The defaults are the Phase 124 hardcoded seeds (retranslateCatalog); the user
    // can override them via setCalibRange before startCalibration. The edited
    // range then flows into SliceService::setCalibParams, replacing the
    // previously hardcoded sweep.
    Q_INVOKABLE double calibTypeStart(int typeIndex) const;
    Q_INVOKABLE double calibTypeEnd(int typeIndex) const;
    Q_INVOKABLE double calibTypeStep(int typeIndex) const;
    /// Apply a user-edited range override for the given mode. Stored on the
    /// CalibrationType so startCalibration dispatches the edited sweep. No-op
    /// when start/end/step are not finite or the index is out of range.
    Q_INVOKABLE void setCalibRange(int typeIndex, double start, double end, double step);

    // -- WP2/WP3: unified dialog parameter storage + save-step metadata --
    /// Editable dialog parameter rows of one mode (empty for the legacy
    /// start/end/step modes). IDs live in the unified storage
    /// start | end | step | print_numbers | test_model | freq_start_x |
    /// freq_end_x | freq_start_y | freq_end_y | shaper_type.
    Q_INVOKABLE int paramFieldCount(int typeIndex) const;
    Q_INVOKABLE QString paramFieldId(int typeIndex, int i) const;
    Q_INVOKABLE QString paramFieldLabel(int typeIndex, int i) const;
    Q_INVOKABLE QString paramFieldUnit(int typeIndex, int i) const;
    Q_INVOKABLE double paramFieldDefault(int typeIndex, int i) const;
    Q_INVOKABLE int paramFieldDecimals(int typeIndex, int i) const;
    /// Save-step result fields read from the printed part (upstream
    /// CalibrationWizardSavePage inputs). Empty for manual-interpretation
    /// modes without a preset write.
    Q_INVOKABLE int resultFieldCount(int typeIndex) const;
    Q_INVOKABLE QString resultFieldId(int typeIndex, int i) const;
    Q_INVOKABLE QString resultFieldLabel(int typeIndex, int i) const;
    Q_INVOKABLE QString resultFieldUnit(int typeIndex, int i) const;
    Q_INVOKABLE int resultFieldDecimals(int typeIndex, int i) const;
    /// True when the mode's save step writes the edited printer preset
    /// (IS frequency / damping, cornering).
    Q_INVOKABLE bool writesPrinterPreset(int typeIndex) const;
    /// Test model radio rows (upstream RadioGroup labels, index =
    /// Calib_Params::test_model) and their default selection.
    static QString beltTemperatureAsset(int start, int end);
    Q_INVOKABLE int testModelCount(int typeIndex) const;
    Q_INVOKABLE QString testModelLabel(int typeIndex, int i) const;
    Q_INVOKABLE int testModelDefault(int typeIndex) const;
    /// Unified parameter storage readback (start / end / step /
    /// print_numbers / test_model / freq_start_x / freq_end_x /
    /// freq_start_y / freq_end_y / shaper_type). Invalid QVariant for an
    /// unknown field or index.
    QString patternInputError(int typeIndex) const;
    Q_INVOKABLE QVariant calibParam(int typeIndex, const QString &fieldId) const;
    /// Unified parameter storage write. Doubles must be finite; test_model
    /// must index testModels. Returns false when rejected. Dialect-dependent
    /// validation (ranges, RRF Y sync, shaper choices) lives in the pure
    /// CalibrationResultBatch + the view model, which own the printer
    /// context this service deliberately does not hold.
    Q_INVOKABLE bool setCalibParam(int typeIndex, const QString &fieldId, const QVariant &value);

    // Progress
    int progress() const { return m_progress; }
    bool isRunning() const { return m_isRunning; }
    int currentStepIndex() const { return m_currentStepIndex; }

    // Actions
    Q_INVOKABLE void startCalibration(int itemIndex);
    void startWithMaterial(int itemIndex, const OWzx::CalibrationMaterial &material,
                           double vfaLayerHeight = 0, double vfaEnd = 0,
                           CalibrationHistoryContext history = {});
    const CalibrationHistoryContext &runHistoryContext() const { return m_runHistory; }
    int runItem() const { return m_currentItem; }
    const OWzx::CalibrationMaterial &runMaterial() const { return m_material; }
    Q_INVOKABLE void cancelCalibration();
    Q_INVOKABLE void goToStep(int stepIndex);
    Q_INVOKABLE void resetCalibration(int itemIndex);

    /// Phase 241 (PAGE-03): Flow Rate two-pass selection (upstream
    /// CalibState CoarseSave -> FineCalibration, Plater.cpp:9784-9791 loads
    /// flowrate-test-pass1.3mf / pass2.3mf per pass). 1 = coarse pass1
    /// (default), 2 = fine pass2. Affects which bundled model the FlowRate
    /// mode loads before slicing.
    Q_INVOKABLE void setFlowRatePass(int pass);
    Q_INVOKABLE int flowRatePass() const { return m_flowRatePass; }

    /// Phase 241 (PAGE-03): symbolic CalibMode accessors for callers outside
    /// this translation unit (the kCalibMode* constants are file-local and
    /// pinned to the upstream Slic3r::CalibMode enum by symbol).
    static int calibModePaLine();
    static int calibModePaPattern();
    static int calibModePaTower();
    static int calibModeFlowRate();

    // History accessors aligned with upstream FlowCalibHeaderView.
    Q_INVOKABLE int historyCount() const;
    Q_INVOKABLE QString historyName(int index) const;
    Q_INVOKABLE QString historyFilamentId(int index) const;
    Q_INVOKABLE float historyKValue(int index) const;
    Q_INVOKABLE float historyFlowRate(int index) const;
    Q_INVOKABLE float historyNozzleDiameter(int index) const;
    Q_INVOKABLE QString historyTimestamp(int index) const;
    /// Only measured PA or flow results are replayable. Machine readbacks
    /// from older archives are sweep settings, not a user measurement.
    bool historyHasUserReading(int index) const;
    bool historyCanEditK(int index) const;
    QString historyTypeId(int index) const;
    Q_INVOKABLE bool historyHasRealReadback(int index) const;
    /// Phase 125 (CALIB-03): status/manual-interpretation notes (no fabricated K).
    Q_INVOKABLE QString historyNotes(int index) const;
    bool historyUsesProjectFilament(int index) const;
    Q_INVOKABLE bool addHistoryEntry(const QString &name, const QString &filamentId,
                                      float kValue, float nozzleDiameter, const QString &timestamp,
                                      bool hasRealReadback = false, const QString &notes = QString(),
                                      float flowRate = 0.0f, bool projectFilament = false,
                                      const QString &typeId = QString());
    static bool validManualHistoryK(float kValue);
    bool deleteHistoryEntry(int index);
    bool updateHistoryEntry(int index, const QString &name, float kValue);
    Q_INVOKABLE bool clearHistory();

signals:
    void progressChanged();
    void isRunningChanged();
    void calibrationFinished(bool success);
    void stepChanged();
    void statusChanged(int typeIndex, int status);
    void historyChanged();
    void catalogChanged();
    void calibrationSliceRequested(int mode, double start, double end, double step,
                                   bool printNumbers, const QString &projectName);

private slots:
    void onTick();
    /// Receive real progress from SliceService instead of the mock timer.
    void onSliceProgressUpdated(int percent, const QString &label);
    /// Slice finished/failed callbacks.
    void onSliceFinished(const QString &estimatedTime);
    void onSliceFailed(const QString &message);

private:
    void startCalibrationSlice();
    /// PA pattern auto-split dispatch: slice every listed plate with the
    /// armed calibration params (upstream Plater::_calib_pa_pattern creates
    /// one plate per arrangement bed, Plater.cpp:17059-17077, and slicing
    /// covers all plates).
    void startCalibrationSlice(const QList<int> &plates);
    bool ownsSlice() const;
    bool ownsCalibrationModel(int mode) const;
    void rememberCalibrationModel(int mode, const QString &asset, const QString &source);
    void setStatus(int typeIndex, CalibrationStatus status);
    void advanceStep();
    /// Phase 241 (PAGE-03): calibration history persistence — JSON file in
    /// AppDataLocation (upstream CaliHistoryDialog persists per-printer
    /// calibration history in the device profile; OWzx stores it locally
    /// because the device channel is out of scope). Loaded once in the
    /// constructor, written on every mutation.
    QString historyFilePath() const;
    QString legacyHistoryTypeId(const CalibrationHistoryEntry &entry) const;
    bool validHistoryReading(const CalibrationHistoryEntry &entry) const;
    void recordRunGuidance();
    void loadHistoryFromDisk();
    bool persistHistoryToDisk() const;
    /// Build the manual-interpretation note for non-PA tower modes
    /// (FlowRate/TempTower/Vol_speed/VFA/Retraction). The result of those
    /// calibrations is read by inspecting the physical print (band/layer
    /// quality), so we never fabricate a K-value.
    static QString manualInterpretationNote(const QString &modeName);

    /// Phase 197: map a CalibMode (6=TempTower, 7=Vol_speed, 8=VFA,
    /// 9=Retraction) to its bundled tower-model qrc path under
    /// qrc:/qml/assets/calib/. Returns an empty string for modes without a
    /// dedicated upstream tower (PA=1, FlowRate=5) -- those keep using the
    /// current-plate geometry. Aligned with the per-mode add_model() calls in
    /// upstream Plater.cpp (calib_temp:9804, calib_max_vol_speed:9853,
    /// calib_VFA:9971, calib_retraction:9930).
    /// Phase 241 (PAGE-03): flowRatePass selects the bundled FlowRate model
    /// (1 = flowrate-test-pass1.3mf coarse, 2 = pass2.3mf fine).
    static QString towerModelQrcPathForMode(int calibMode, int flowRatePass = 1, int testModel = 0);
    /// Phase 197: extract a bundled qrc tower model to a temp file so
    /// libslic3r's Model::read_from_file (which uses plain filesystem I/O, not
    /// Qt's qrc virtual FS) can load it. Returns the temp file path on success
    /// or an empty string on failure (qrc missing / write failed). The caller
    /// removes the temporary file when the asynchronous reader finishes.
    static QString extractQrcToTempFile(const QString &qrcPath);

    QList<CalibrationType> m_calibTypes;
    QMap<int, CalibrationStatus> m_statusMap; // typeIndex -> status
    QList<CalibrationHistoryEntry> m_history; // Calibration history records
    int m_progress = 0;
    bool m_isRunning = false;
    int m_currentItem = -1;
    OWzx::CalibrationMaterial m_material;
    CalibrationHistoryContext m_runHistory;
    int m_currentStepIndex = -1;
    QTimer *m_timer = nullptr;
    /// SliceService reference injected by setSliceService for calibration slices.
    SliceService *m_sliceService = nullptr;
    /// Phase 197: ProjectService reference injected by setProjectService.
    /// Used by the tower modes to loadFile() a dedicated tower model before the
    /// slice starts (mirrors upstream Plater::add_model). Null when not injected
    /// (tower modes then fall back to the legacy current-plate geometry path).
    ProjectService *m_projectService = nullptr;
    ModelImporter m_modelImporter;
    /// Phase 197: true while a dedicated tower-model loadFile() is in flight.
    /// Gates the one-shot loadFinished connection in startCalibration so a
    /// later user-initiated loadFile is not mistaken for the calibration load.
    bool m_pendingCalibTowerLoad = false;
    quint64 m_runSerial = 0;
    quint64 m_sliceGeneration = 0;
    /// Plates of the active multi-plate run (PA pattern auto-split). Empty
    /// for the historical single-plate flow: sliceFinished keeps its legacy
    /// meaning there. A multi-plate run completes through sliceAllCompleted;
    /// per-plate sliceFinished signals and any plateSliceFailed fail or
    /// finish the whole run.
    QList<int> m_runPlates;
    /// The run's stable logical-bed assignment, planned once per PA pattern
    /// run and forwarded to every plate's slice job (no per-job
    /// re-arrangement). Planned again on every start - including retries -
    /// so the assignment always matches the current combination.
    OWzx::PaPatternPlan m_runPatternPlan;
    // One live calibration scene. The resource selects the geometry; the
    // project token identifies this import even after its temporary file is gone.
    struct CalibrationModel {
        int mode = 0;
        QString asset;
        QString source;
        quint64 objectId = 0;
        quint64 fingerprint = 0;
        /// Plates the calibration scene spans (1 = the historical single
        /// scene; PA pattern auto-split records one handle plate per bed).
        int plateCount = 1;
    } m_model;
    QMetaObject::Connection m_modelEdited;
    /// Phase 241 (PAGE-03): selected Flow Rate pass (1=coarse pass1, 2=fine
    /// pass2). Selects the bundled flowrate-test-passN.3mf model.
    int m_flowRatePass = 1;
};
