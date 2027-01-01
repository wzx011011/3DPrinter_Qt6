#pragma once

#include <QAbstractItemModel>
#include <QByteArray>
#include <QColor>
#include <QFuture>
#include <QHash>
#include <QObject>
#include <QPointer>
#include <QVariantList>
#include <QVariantMap>
#include <QVector>
#include <array>
#include <atomic>
#include <functional>
#include <limits>
#include <memory>
#include <vector>
#include "core/rendering/SceneRenderStore.h"
#include "core/rendering/TickCodeTypes.h"
#include "core/services/PreviewRenderPackage.h"

class QTimer;

class SliceService;
class ProjectService;
class ConfigViewModel;
class UndoRedoManager;

// P1 (preview direct hand-off): the structured slice result delivered by
// SliceService::activeProcessorResult(). Declared so the direct entry point
// below can name it; the definition is only needed in the .cpp.
namespace Slic3r
{
struct GCodeProcessorResult;
}

class PreviewViewModel final : public QObject
{
  Q_OBJECT
  Q_PROPERTY(int progress READ progress NOTIFY progressChanged)
  Q_PROPERTY(bool slicing READ slicing NOTIFY sliceLifecycleChanged)
  Q_PROPERTY(bool isPlaying READ isPlaying NOTIFY playbackChanged)
  /// 上游无时间轴播放，OWzx 增强：upstream holds no playback facility at all
  /// (GCodeViewer.hpp:214-215 only stores the m_moves_slider/m_layers_slider
  /// IMSlider pointers; IMSlider.hpp has no play/pause), so the speed knob is
  /// OWzx-native. Multiplier clamped to [0.25, 8]; the play timer cadence is
  /// baseInterval/speed and is re-applied live while playing.
  Q_PROPERTY(double playbackSpeed READ playbackSpeed WRITE setPlaybackSpeed NOTIFY playbackChanged)
  Q_PROPERTY(QString estimatedTime READ estimatedTime NOTIFY statisticsAndLegendChanged)
  Q_PROPERTY(bool previewReady READ previewReady NOTIFY sliceLifecycleChanged)
  Q_PROPERTY(bool externalGcodeReadOnly READ externalGcodeReadOnly NOTIFY sliceLifecycleChanged)
  Q_PROPERTY(bool canExportToolpathsObj READ canExportToolpathsObj NOTIFY sliceLifecycleChanged)
  /// Background OBJ export state for the page (in-flight pill, cancel) and
  /// the File > Export entry gate.
  Q_PROPERTY(bool toolpathsExportRunning READ toolpathsExportRunning NOTIFY toolpathsExportChanged)
  Q_PROPERTY(double toolpathsExportProgress READ toolpathsExportProgress NOTIFY toolpathsExportChanged)
  Q_PROPERTY(QString previewStatusText READ previewStatusText NOTIFY sliceLifecycleChanged)
  Q_PROPERTY(QString currentLayerLabel READ currentLayerLabel NOTIFY layerRangeChanged)
  Q_PROPERTY(QString currentMoveLabel READ currentMoveLabel NOTIFY cursorChanged)
  Q_PROPERTY(QString plateSummary READ plateSummary NOTIFY sliceLifecycleChanged)
  Q_PROPERTY(QString warningSummary READ warningSummary NOTIFY sliceLifecycleChanged)
  Q_PROPERTY(int layerCount READ layerCount NOTIFY layerRangeChanged)
  Q_PROPERTY(int currentLayerMin READ currentLayerMin NOTIFY layerRangeChanged)
  Q_PROPERTY(int currentLayerMax READ currentLayerMax NOTIFY layerRangeChanged)
  /// Upstream SequentialSlider (moves slider) window: the move index range
  /// the slider spans. With topLayerOnly on (default) it covers the moves of
  /// the CURRENT TOP layer only (upstream update_view_full_range sets the
  /// enabled range to [top-layer first vertex .. layer-range last vertex]);
  /// with it off it covers the whole selected layer window. The slider maps
  /// from..to onto this window so one pixel steps one move, and tool-change
  /// stripes are positioned within it.
  Q_PROPERTY(int moveWindowStart READ moveWindowStart NOTIFY layerRangeChanged)
  /// Inclusive last move index of the slider window (moveWindowEnd == the
  /// end-of-window cursor position, so parking at the window end matches
  /// upstream SetHigherValue(max)).
  Q_PROPERTY(int moveWindowEnd READ moveWindowEnd NOTIFY layerRangeChanged)
  /// Single-layer mode aligned with upstream IMSlider::switch_one_layer_mode.
  Q_PROPERTY(bool singleLayer READ singleLayer WRITE setSingleLayer NOTIFY layerRangeChanged)
  Q_PROPERTY(int moveCount READ moveCount NOTIFY cursorChanged)
  Q_PROPERTY(int currentMove READ currentMove NOTIFY cursorChanged)
  Q_PROPERTY(int currentMoveEnd READ currentMoveEnd NOTIFY cursorChanged)
  Q_PROPERTY(QString currentTime READ currentTime NOTIFY cursorChanged)
  Q_PROPERTY(int gcodeLineCount READ gcodeLineCount NOTIFY gcodeWindowChanged)
  Q_PROPERTY(int currentGcodeLine READ currentGcodeLine NOTIFY gcodeWindowChanged)
  /// gcode-window-follow: window-local index into gcodeLines of the row
  /// flagged `current` (-1 while the window is empty). Upstream keeps the
  /// selected line on screen by re-deriving the window rows on every
  /// m_selected_line_id change (GCodeViewer.cpp:876-886); the Qt window
  /// builder (rebuildGcodeLineWindow) likewise recenters per rebuild, but
  /// the QVariantList re-assign resets the QML ListView to the top -- this
  /// exposes the current row's position so the view can follow it during
  /// playback.
  Q_PROPERTY(int currentGcodeRowIndex READ currentGcodeRowIndex NOTIFY gcodeWindowChanged)
  Q_PROPERTY(QVariantList gcodeLines READ gcodeLines NOTIFY gcodeWindowChanged)
  Q_PROPERTY(QVariantList roleTimeRows READ roleTimeRows NOTIFY statisticsAndLegendChanged)
  Q_PROPERTY(QVariantList legendItems READ legendItems NOTIFY statisticsAndLegendChanged)
  /// Legend rendering type aligned with upstream GCodeViewer legend: 0=discrete, 1=gradient, 2=extruder.
  Q_PROPERTY(int legendType READ legendType NOTIFY statisticsAndLegendChanged)
  /// Gradient legend title with the upstream unit suffix
  /// (GCodeViewer.cpp:4615-4641: "Speed (mm/s)", "Layer height (mm)",
  /// "Temperature (℃)", ...). Empty for discrete legends.
  Q_PROPERTY(QString legendGradientTitle READ legendGradientTitle NOTIFY statisticsAndLegendChanged)
  /// True when the gradient values are LENGTH quantities (mm) -- the only
  /// quantities the upstream imperial display converts to inches
  /// (use_inches consumers; GCodeViewer.cpp:3469 / :4074 convert filament
  /// lengths and distances, never speed/temperature/fan/flow/time).
  Q_PROPERTY(bool legendGradientIsLength READ legendGradientIsLength NOTIFY statisticsAndLegendChanged)
  Q_PROPERTY(QString legendGradientMinLabel READ legendGradientMinLabel NOTIFY statisticsAndLegendChanged)
  Q_PROPERTY(QString legendGradientMaxLabel READ legendGradientMaxLabel NOTIFY statisticsAndLegendChanged)
  Q_PROPERTY(QString legendGradientMinColor READ legendGradientMinColor NOTIFY statisticsAndLegendChanged)
  Q_PROPERTY(QString legendGradientMaxColor READ legendGradientMaxColor NOTIFY statisticsAndLegendChanged)
  // P17.3/P17.6: 10-step gradient legend rows (position/color/value,
  // upstream append_range), FeatureType extra columns, ColorPrint extras,
  // and the upstream Prepare time (elapsed before the first extrusion).
  Q_PROPERTY(QVariantList legendGradientStops READ legendGradientStops NOTIFY statisticsAndLegendChanged)
  Q_PROPERTY(QVariantList legendRoleColumns READ legendRoleColumns NOTIFY statisticsAndLegendChanged)
  Q_PROPERTY(int colorChangeCount READ colorChangeCount NOTIFY statisticsAndLegendChanged)
  Q_PROPERTY(QVariantList customGcodeRows READ customGcodeRows NOTIFY gcodeWindowChanged)
  Q_PROPERTY(QString prepareTime READ prepareTime NOTIFY statisticsAndLegendChanged)
  // P17.7: upstream top_layer_only — while the sequential view is scrubbed,
  // segments outside the top layer render in Neutral_Color (GV.cpp:3285).
  Q_PROPERTY(bool topLayerOnly READ topLayerOnly WRITE setTopLayerOnly NOTIFY viewOptionsChanged)
  // P17.12: upstream preview_dim_previous_layers — while scrubbing the layer
  // slider, layers below the current one render darkened so only the viewed
  // layer is at full brightness (Preferences.cpp:1908-1915; dim applied in
  // libvgcode ViewerImpl.cpp:1225-1290).
  Q_PROPERTY(bool dimPreviousLayers READ dimPreviousLayers WRITE setDimPreviousLayers NOTIFY viewOptionsChanged)
  // P17.9: full-config key/values parsed from the `; key = value` header
  // block (upstream apply_config(DynamicPrintConfig) from the gcode file).
  Q_PROPERTY(QVariantMap fullConfig READ fullConfig NOTIFY statisticsAndLegendChanged)
  Q_PROPERTY(QString totalTime READ totalTime NOTIFY statisticsAndLegendChanged)
  /// A new package or time mode can replace all samples at the same count.
  Q_PROPERTY(int layerTimeSampleCount READ layerTimeCount NOTIFY layerTimesChanged)
  Q_PROPERTY(QString filamentUsed READ filamentUsed NOTIFY statisticsAndLegendChanged)
  Q_PROPERTY(QString filamentWeight READ filamentWeight NOTIFY statisticsAndLegendChanged)
  Q_PROPERTY(int extrudeMoveCount READ extrudeMoveCount NOTIFY statisticsAndLegendChanged)
  Q_PROPERTY(int travelMoveCount READ travelMoveCount NOTIFY statisticsAndLegendChanged)
  Q_PROPERTY(int toolChangeCount READ toolChangeCount NOTIFY statisticsAndLegendChanged)
  Q_PROPERTY(QString avgSpeed READ avgSpeed NOTIFY statisticsAndLegendChanged)
  Q_PROPERTY(QString estimatedCost READ estimatedCost NOTIFY statisticsAndLegendChanged)
  Q_PROPERTY(bool hasConflict READ hasConflict NOTIFY statisticsAndLegendChanged)
  Q_PROPERTY(QString conflictObjectName1 READ conflictObjectName1 NOTIFY statisticsAndLegendChanged)
  Q_PROPERTY(QString conflictObjectName2 READ conflictObjectName2 NOTIFY statisticsAndLegendChanged)
  Q_PROPERTY(double conflictHeightMm READ conflictHeightMm NOTIFY statisticsAndLegendChanged)
  Q_PROPERTY(int conflictLayer READ conflictLayer NOTIFY statisticsAndLegendChanged)
  Q_PROPERTY(QString conflictMessage READ conflictMessage NOTIFY statisticsAndLegendChanged)
  /// Upstream GLCanvas3D.cpp:12314-12342 gates the conflict warning on
  /// `has_data && is_contained_in_bed && conflict` -- when the toolpaths
  /// already lie outside the build volume, the outside error takes
  /// precedence and the conflict banner stays hidden. Computed off-thread in
  /// PreviewGeometryBuilder from the sliced extrusion moves vs the bed shape
  /// (upstream BuildVolume::all_paths_inside); stays true while no bed shape
  /// is known (e.g. external G-code loads).
  Q_PROPERTY(bool toolpathsContainedInBed READ toolpathsContainedInBed NOTIFY statisticsAndLegendChanged)
  Q_PROPERTY(QStringList viewModes READ viewModes CONSTANT)
  Q_PROPERTY(int viewModeIndex READ viewModeIndex WRITE setViewModeIndex NOTIFY viewOptionsChanged)
  Q_PROPERTY(bool currentViewModeAvailable READ currentViewModeAvailable NOTIFY viewOptionsChanged)
  Q_PROPERTY(QString currentViewModeStatus READ currentViewModeStatus NOTIFY viewOptionsChanged)
  /// Visibility controls exposed by the upstream GCodeViewer for the active
  /// view type (GCodeViewer.cpp:4944-5010, :5028-5039).
  Q_PROPERTY(bool roleVisibilityAvailable READ roleVisibilityAvailable NOTIFY viewOptionsChanged)
  Q_PROPERTY(bool extruderVisibilityAvailable READ extruderVisibilityAvailable NOTIFY viewOptionsChanged)
  Q_PROPERTY(bool moveVisibilityAvailable READ moveVisibilityAvailable NOTIFY viewOptionsChanged)
  Q_PROPERTY(bool travelVisibilityAvailable READ travelVisibilityAvailable NOTIFY viewOptionsChanged)
  /// Normal/Stealth mode aligned with upstream PrintEstimatedStatistics modes.
  Q_PROPERTY(bool stealthMode READ stealthMode WRITE setStealthMode NOTIFY viewOptionsChanged)
  /// Travel visibility toggle aligned with upstream GCodeViewer.
  Q_PROPERTY(bool showTravelMoves READ showTravelMoves WRITE setShowTravelMoves NOTIFY viewOptionsChanged)
  /// Phase 237 (VIEW-01): G-code window visibility toggle (upstream View
  /// menu "Show G-code Window" / key C, MainFrame.cpp:2623-2629; upstream
  /// persists it as the app_config show_gcode_window flag). Drives the
  /// PreviewPage right-panel G-code source view.
  Q_PROPERTY(bool showGcodeWindow READ showGcodeWindow WRITE setShowGcodeWindow NOTIFY viewOptionsChanged)
  /// Bed-grid visibility aligned with upstream GCodeViewer show_bed.
  Q_PROPERTY(bool showBed READ showBed WRITE setShowBed NOTIFY viewOptionsChanged)
  /// Ghost-shell (un-sliced model outline) visibility for the preview
  /// options panel. Upstream GCodeViewer renders the shells lit translucent
  /// (Shells alpha 0.15, GCodeViewer.hpp set_shell_transparency) whenever the
  /// preview is active; this exposes that state as a real user toggle.
  Q_PROPERTY(bool showShells READ showShells WRITE setShowShells NOTIFY viewOptionsChanged)
  /// Tool marker visibility aligned with upstream GCodeViewer show_marker.
  Q_PROPERTY(bool showMarker READ showMarker WRITE setShowMarker NOTIFY viewOptionsChanged)
  /// Phase 238 (PREV-03): per-move-type visibility toggles aligned with the
  /// upstream GCodeViewer options_items legend checkboxes (GCodeViewer.cpp:
  /// 913-921: Travel, Retract, Unretract, Wipe, Seam). Wipe defaults to false
  /// matching the existing travel-after-first-view behavior note above
  /// (upstream Travels/Wipes default hidden); retract/unretract/seam default
  /// visible (upstream Retractions/Unretractions/Seams buffers).
  Q_PROPERTY(bool showRetractMoves READ showRetractMoves WRITE setShowRetractMoves NOTIFY viewOptionsChanged)
  Q_PROPERTY(bool showUnretractMoves READ showUnretractMoves WRITE setShowUnretractMoves NOTIFY viewOptionsChanged)
  Q_PROPERTY(bool showWipeMoves READ showWipeMoves WRITE setShowWipeMoves NOTIFY viewOptionsChanged)
  Q_PROPERTY(bool showSeamMarks READ showSeamMarks WRITE setShowSeamMarks NOTIFY viewOptionsChanged)
  /// ToolChanges ("Filament changes") legend row toggle aligned with the
  /// upstream m_options ToolChanges branch (GCodeViewer.cpp:3901-3904 calls
  /// toggle_option_visibility). PREVIEW-ALIGN 2026-10-19: the parse now
  /// emits a KindToolChange tick marker at every T-command position (the
  /// same kMarkerTickHeight stand-in the other point kinds use), gated by
  /// this flag -- the row is no longer a legend-only shell.
  Q_PROPERTY(bool showToolChanges READ showToolChanges WRITE setShowToolChanges NOTIFY viewOptionsChanged)
  /// Phase 238 (PREV-05): filament usage split aligned with the upstream
  /// statistics columns Model/Support/Flushed/Tower
  /// (GCodeViewer.cpp:5161-5277 append_headers/columns; volume accounting in
  /// GCodeProcessor.cpp:3002-3010). Rows are {key,label,lengthText,weightText,
  /// lengthM,weightG} in upstream column order.
  Q_PROPERTY(QVariantList filamentSplit READ filamentSplit NOTIFY statisticsAndLegendChanged)
  /// Phase 238 (PREV-05): true while the stealth total time is the x1.4
  /// heuristic instead of a parsed "; estimated printing time (silent mode)"
  /// comment (upstream writes normal/silent mode headers, GCodeProcessor.cpp
  /// TimeProcessor "; estimated printing time (normal mode) = ").
  Q_PROPERTY(bool stealthTimeEstimated READ stealthTimeEstimated NOTIFY statisticsAndLegendChanged)
  /// Phase 238 (PREV-05): filament price per kg actually used for the cost
  /// estimate. Sourced from the "; filament_cost = " gcode config block
  /// (upstream filament_cost config key, GCodeProcessor.cpp:1252-1260; default
  /// DEFAULT_FILAMENT_COST 29.99, GCodeProcessor.cpp:49). 0 when no price is
  /// known at all.
  Q_PROPERTY(double filamentPricePerKg READ filamentPricePerKg NOTIFY statisticsAndLegendChanged)
  /// Used tools carry their zero-based IDs, display labels, colors, visibility
  /// and formatted usage. The menu also offers unused physical spools.
  Q_PROPERTY(QVariantList mixedRecipeRows READ mixedRecipeRows NOTIFY extruderRowsChanged)
  Q_PROPERTY(QVariantList extruderVisibilities READ extruderVisibilities NOTIFY extruderRowsChanged)
  Q_PROPERTY(QVariantList configuredTools READ configuredTools NOTIFY configuredToolsChanged)
  Q_PROPERTY(QAbstractItemModel *toolChangeBands READ toolChangeBands CONSTANT)
  /// Tool-position tooltip data aligned with upstream GCodeViewer::Marker::render.
  Q_PROPERTY(bool hasToolPosition READ hasToolPosition NOTIFY cursorChanged)
  Q_PROPERTY(double toolX READ toolX NOTIFY cursorChanged)
  Q_PROPERTY(double toolY READ toolY NOTIFY cursorChanged)
  Q_PROPERTY(double toolZ READ toolZ NOTIFY cursorChanged)
  Q_PROPERTY(double toolFeedrate READ toolFeedrate NOTIFY cursorChanged)
  Q_PROPERTY(double toolFanSpeed READ toolFanSpeed NOTIFY cursorChanged)
  Q_PROPERTY(double toolTemperature READ toolTemperature NOTIFY cursorChanged)
  Q_PROPERTY(double toolWidth READ toolWidth NOTIFY cursorChanged)
  Q_PROPERTY(double toolLayerTime READ toolLayerTime NOTIFY cursorChanged)
  Q_PROPERTY(double toolAcceleration READ toolAcceleration NOTIFY cursorChanged)
  Q_PROPERTY(int toolExtruderId READ toolExtruderId NOTIFY cursorChanged)
  Q_PROPERTY(int toolLayer READ toolLayer NOTIFY cursorChanged)
  Q_PROPERTY(int toolMoveIndex READ toolMoveIndex NOTIFY cursorChanged)
  Q_PROPERTY(bool toolIsExtrusion READ toolIsExtrusion NOTIFY cursorChanged)
  /// Expanded tooltip table fields aligned with the upstream 14-row property
  /// table (GCodeViewer.cpp:430-475): move kind (upstream EMoveType), role
  /// string (upstream EGCodeExtrusionRole "Line Type" row), move height /
  /// length / volumetric flow / jerk / pressure advance, and the Time row
  /// (cumulative get_time_dhms + per-move seconds, GCodeViewer.cpp:474-475).
  Q_PROPERTY(int toolKind READ toolKind NOTIFY cursorChanged)
  Q_PROPERTY(QString toolTypeText READ toolTypeText NOTIFY cursorChanged)
  Q_PROPERTY(QString toolLineTypeText READ toolLineTypeText NOTIFY cursorChanged)
  Q_PROPERTY(double toolHeight READ toolHeight NOTIFY cursorChanged)
  Q_PROPERTY(double toolLength READ toolLength NOTIFY cursorChanged)
  Q_PROPERTY(double toolFlowRate READ toolFlowRate NOTIFY cursorChanged)
  Q_PROPERTY(double toolJerk READ toolJerk NOTIFY cursorChanged)
  Q_PROPERTY(double toolPressureAdvance READ toolPressureAdvance NOTIFY cursorChanged)
  Q_PROPERTY(QString toolEstimatedTime READ toolEstimatedTime NOTIFY cursorChanged)
  Q_PROPERTY(double toolMoveTimeSecs READ toolMoveTimeSecs NOTIFY cursorChanged)
  /// Per-view-type detail rendered after "Speed: N" on the second info line
  /// (upstream detail switch, GCodeViewer.cpp:361-415); empty when the view
  /// mode has no detail (Feedrate etc.), like upstream detail_buf[0]=='\0'.
  Q_PROPERTY(QString toolDetailText READ toolDetailText NOTIFY cursorChanged)
  /// ENABLE_ACTUAL_SPEED_DEBUG profile rows (GCodeViewer.cpp:1735-1787):
  /// {pos,speed,internal} for the segments sharing the current gcode line,
  /// zero-delta points dropped, consecutive duplicate speeds (0.1 precision)
  /// compressed. Rows feed the "Actual speed profile" plot + table.
  Q_PROPERTY(bool toolActualSpeedExist READ toolActualSpeedExist NOTIFY cursorChanged)
  Q_PROPERTY(QVariantList toolActualSpeedProfile READ toolActualSpeedProfile NOTIFY cursorChanged)
  Q_PROPERTY(double toolActualSpeedYMin READ toolActualSpeedYMin NOTIFY cursorChanged)
  Q_PROPERTY(double toolActualSpeedYMax READ toolActualSpeedYMax NOTIFY cursorChanged)
  /// Sequential-print draw mode aligned with the upstream IMSlider
  /// dmSequentialFffPrint: GUI_Preview.cpp:582-583 hands the current plate's
  /// PrintSequence::ByObject state to IMSlider::SetDrawMode. Gates the rail
  /// add-menu insertion items (IMSlider.cpp:1492) and the color-change chain.
  Q_PROPERTY(bool sequentialPrint READ sequentialPrint NOTIFY statisticsAndLegendChanged)
  /// Upstream IMSlider m_can_change_color composite: true unless a
  /// multi-filament profile's plate uses a second (non-support) extruder
  /// (GUI_Preview.cpp:462-506), AND not spiral vase (IMSlider.cpp:340), AND
  /// not the sequential draw mode (IMSlider.cpp:324). Gates the rail's
  /// Change Filament submenu (IMSlider.cpp:1519-1523, :1571-1575).
  Q_PROPERTY(bool canChangeColor READ canChangeColor NOTIFY statisticsAndLegendChanged)
  Q_PROPERTY(QVariantList tickMarks READ tickMarks NOTIFY tickMarksChanged)
  Q_PROPERTY(int tickMarkCount READ tickMarkCount NOTIFY tickMarksChanged)
  /// Batch 4A (rail polish): vertical-rail color-band segments (upstream
  /// IMSlider::draw_colored_band, IMSlider.cpp:619-697). One map per segment
  /// {startLayer, endLayer, color} covering [0, layerCount-1]; the base band
  /// is the active filament color, each ToolChange/ColorChange tick recolors
  /// the span FROM its layer upward with the tick's target color. Recomputed
  /// whenever ticks are added/edited/removed or the plate/result switches.
  Q_PROPERTY(QVariantList layerRailBands READ layerRailBands NOTIFY layerRailBandsChanged)
  /// Per-role extrusion visibility (render-side filter, no repack).
  /// Rows are emitted in ascending canonical libvgcode EGCodeExtrusionRole
  /// index order (1..19 except 0 None and 14 Custom).
  Q_PROPERTY(QVariantList roleVisibilities READ roleVisibilities NOTIFY viewOptionsChanged)
  /// Dense 20-bool mask for the renderer (canonical libvgcode index 0..19).
  /// Distinct from roleVisibilities (18 QVariantMap rows for the UI Repeater):
  /// the renderer's synchronize expects a flat 20-element bool list indexed
  /// by canonical role. Binding roleVisibilities (18 maps) here would defeat
  /// the render-side filter (Phase 55 code-review Critical fix).
  Q_PROPERTY(QVariantList roleVisibilityMask READ roleVisibilityMask NOTIFY viewOptionsChanged)

public:
  // Phase 118 (TICK-02/TICK-03): projectService_ injected so tick CRUD can
  // write back into libslic3r's model->plates_custom_gcodes (BBS path) and
  // trigger a re-slice. Mirrors EditorViewModel's injection.
  explicit PreviewViewModel(ProjectService *projectService, SliceService *sliceService, QObject *parent = nullptr);
  ~PreviewViewModel() override;
  void setUndoRedoManager(UndoRedoManager *manager);

  int progress() const;
  bool slicing() const;
  bool isPlaying() const;
  /// 上游无时间轴播放，OWzx 增强：playback speed multiplier in [0.25, 8].
  double playbackSpeed() const;
  QString estimatedTime() const;
  bool previewReady() const;
  bool canEditLayerInstructions() const;
  bool externalGcodeReadOnly() const { return externalGcodeReadOnly_; }
  bool canExportToolpathsObj() const;
  bool toolpathsExportRunning() const { return toolpathsExportRunning_; }
  double toolpathsExportProgress() const { return toolpathsExportProgress_; }
  Q_INVOKABLE bool exportToolpathsToObj(const QString &objPath);
  Q_INVOKABLE void cancelToolpathsExport();
  bool packageIsPreviewable(const std::shared_ptr<const OWzx::PreviewRenderPackage> &pkg) const;
  using ExternalGcodeDone = std::function<void(std::shared_ptr<const OWzx::PreviewRenderPackage>)>;
  void prepareExternalGcodeAsync(const QString &filePath, ExternalGcodeDone done);
  // Synchronous C++ entry points for parser tests and benchmarks.
  std::shared_ptr<const OWzx::PreviewRenderPackage> prepareExternalGcode(const QString &filePath);
  bool applyPreparedExternalGcode(const std::shared_ptr<const OWzx::PreviewRenderPackage> &pkg,
                                  const QString &filePath);
  QString previewStatusText() const;
  QString currentLayerLabel() const;
  QString currentMoveLabel() const;
  QString plateSummary() const;
  QString warningSummary() const;
  int layerCount() const { return layerCount_; }
  int currentLayerMin() const { return currentLayerMin_; }
  int currentLayerMax() const { return currentLayerMax_; }
  /// Slider window (see the Q_PROPERTY block): [moveWindowStart,
  /// moveWindowEnd] are inclusive move indices of the scrub window.
  int moveWindowStart() const;
  int moveWindowEnd() const;
  bool singleLayer() const { return singleLayer_; }
  int moveCount() const { return moveCount_; }
  int currentMove() const { return currentMove_; }
  // The slider selects a vertex. GPU draw ranges use an exclusive end.
  int currentMoveEnd() const { return currentMove_ < moveCount_ ? currentMove_ + 1 : moveCount_; }
  /// Elapsed time at the current move position, aligned with upstream IMSlider get_label.
  QString currentTime() const;
  /// Elapsed time at an arbitrary move position, aligned with upstream IMSlider hover labels.
  Q_INVOKABLE QString timeAtMove(int moveIndex) const;
  // Shared C++ render bus (Phase C): preview payloads publish directly into
  // SceneRenderStore instead of crossing QML as a QByteArray binding.
  void setSceneRenderStore(OWzx::SceneRenderStore *store);
  void setConfigViewModel(ConfigViewModel *config);
  OWzx::SceneRenderStore *sceneRenderStore() const { return m_sceneRenderStore; }
  // C++-only accessor retained for unit tests inspecting packed GCV1 output
  // (materialized lazily on demand from activePackage_).
  const QByteArray &gcodePreviewData() const;
  int gcodeLineCount() const { return gcodeLineCount_; }
  int currentGcodeLine() const { return currentGcodeLine_; }
  int currentGcodeRowIndex() const { return currentGcodeRowIndex_; }
  QVariantList gcodeLines() const { return gcodeLines_; }
  void retranslatePreview();
  QVariantList legendItems() const { return legendItems_; }
  int legendType() const { return m_legendType; }
  QString legendGradientTitle() const { return m_legendGradTitle; }
  bool legendGradientIsLength() const
  {
    return viewModeIndex_ == VT_Height || viewModeIndex_ == VT_Width;
  }
  QString legendGradientMinLabel() const { return m_legendGradMinLabel; }
  QString legendGradientMaxLabel() const { return m_legendGradMaxLabel; }
  QString legendGradientMinColor() const { return m_legendGradMinColor; }
  QString legendGradientMaxColor() const { return m_legendGradMaxColor; }
  QVariantList legendGradientStops() const;
  QVariantList legendRoleColumns() const;
  bool topLayerOnly() const { return m_topLayerOnly; }
  void setTopLayerOnly(bool on);
  bool dimPreviousLayers() const { return m_dimPreviousLayers; }
  void setDimPreviousLayers(bool on);
  Q_INVOKABLE QString fullConfigValue(const QString &key) const;
  int colorChangeCount() const;
  QVariantList customGcodeRows() const;
  QVariantMap fullConfig() const;
  QString prepareTime() const;
  QString totalTime() const { return totalTime_; }
  QString filamentUsed() const { return filamentUsed_; }
  QString filamentWeight() const { return filamentWeight_; }
  int extrudeMoveCount() const { return extrudeMoveCount_; }
  int travelMoveCount() const { return travelMoveCount_; }
  int toolChangeCount() const { return toolChangeCount_; }
  QString avgSpeed() const { return avgSpeed_; }
  QString estimatedCost() const { return estimatedCost_; }
  bool hasConflict() const { return hasConflict_; }
  QString conflictObjectName1() const { return conflictObjectName1_; }
  QString conflictObjectName2() const { return conflictObjectName2_; }
  double conflictHeightMm() const { return conflictHeightMm_; }
  int conflictLayer() const { return conflictLayer_; }
  QString conflictMessage() const;
  bool toolpathsContainedInBed() const { return toolpathsContainedInBed_; }
  Q_INVOKABLE void jumpToConflictLayer();
  /// Upstream NotificationManager.cpp:2717-2762 "Jump to" affordance: the
  /// conflict banner's locate entry emits conflictLocateRequested(name1,
  /// name2) so the page shell can select the conflicted objects in the
  /// Prepare tab. No-op while no conflict is loaded.
  Q_INVOKABLE void locateConflict();
  /// Per-role time breakdown aligned with upstream PrintEstimatedStatistics::roles_times.
  QVariantList roleTimeRows() const;
  Q_INVOKABLE int roleTimeCount() const;
  Q_INVOKABLE QString roleTimeName(int i) const;
  Q_INVOKABLE QString roleTimeValue(int i) const;
  Q_INVOKABLE double roleTimePercent(int i) const;
  /// Per-layer time chart data aligned with upstream IMSlider m_layers_times.
  Q_INVOKABLE int layerTimeCount() const;
  Q_INVOKABLE float layerTimeAt(int layer) const;  // seconds
  /// Phase 238 (PREV-04): cumulative elapsed time at the END of a layer
  /// (upstream IMSlider m_layers_times is cumulative, IMSlider.cpp:307-308;
  /// the tick hover tooltip reads the layer BELOW the tick, IMSlider.cpp:774-781).
  Q_INVOKABLE float layerTimeCumulative(int layer) const;  // seconds
  /// Phase 238 (PREV-04): formatted cumulative layer time for the tick tooltip.
  Q_INVOKABLE QString layerTimeLabel(int layer) const;
  Q_INVOKABLE float maxLayerTime() const;
  Q_INVOKABLE float minLayerTime() const;
  Q_INVOKABLE float avgLayerTime() const;
  /// Per-layer Z height for the upstream IMSlider hover tooltip.
  Q_INVOKABLE float layerZAt(int layer) const;
  /// Tool-change positions aligned with upstream IMSlider colored bands.
  Q_INVOKABLE int toolChangePositionCount() const;
  Q_INVOKABLE int toolChangePositionAt(int i) const;  // move index
  Q_INVOKABLE int toolChangeExtruderIdAt(int i) const; // extruder ID at that point
  QAbstractItemModel *toolChangeBands() const;
  QVariantList configuredTools() const;
  Q_INVOKABLE int initialExtruderId() const;
  /// External files can carry their own palette. For editor results, use
  /// ConfigViewModel colors (or plate colors when running without a config).
  Q_INVOKABLE QString extruderColor(int extruderId) const;
  /// Configured physical colors indexed by the actual tool ID, with gaps.
  QStringList configuredExtruderColors() const;
  /// Physical spool count. Use configuredTools() for selectable IDs.
  Q_INVOKABLE int configuredExtruderCount() const;
  /// Sequential-print draw mode (see the Q_PROPERTY block).
  bool sequentialPrint() const;
  /// Composite color-change permission (see the Q_PROPERTY block).
  bool canChangeColor() const;
  /// Phase 238 (PREV-04): the default color-change palette shown in the
  /// ColorChange picker (upstream GCodeProcessor Default_Colors,
  /// GCodeProcessor.cpp:2305-2312).
  Q_INVOKABLE QStringList defaultColorChangePalette() const;
  /// Per-extruder filament usage aligned with upstream all-plate statistics.
  Q_INVOKABLE int extruderCount() const;
  Q_INVOKABLE double extruderUsedLength(int extruderId) const;  // meters
  Q_INVOKABLE double extruderUsedWeight(int extruderId) const;  // grams
  bool loadGCodeForPreview(const QString &filePath);
  /// P1 (preview direct hand-off): builds the whole preview state (segments,
  /// layer/move tables, role and width data, stats, GCV1 payload) directly
  /// from the structured GCodeProcessorResult the slice worker produced --
  /// the upstream load_as_gcode consumption model (GCodeViewer.hpp:186),
  /// no text re-parse. `gcodePath` is the exported file (kept for the
  /// G-code source window / config footer, filled by a deferred file pass so
  /// preview readiness is not blocked by text I/O). Dual entry with
  /// rebuildFromGCode: both feed the SAME segment store and share the pack
  /// path (recolorAndPackSegments) -- 单一结构双入口.
  bool loadFromProcessorResult(const Slic3r::GCodeProcessorResult &result,
                               const QString &gcodePath);
  /// Phase B: diagnostics for verifying zero-reparse plate switches and cache hits.
  Q_INVOKABLE qint64 gcodeTextParseCount() const { return gcodeTextParseCount_; }
  Q_INVOKABLE qint64 previewPackageApplyCount() const { return previewPackageApplyCount_; }
  /// Preview view modes. Rows 0..9 mirror the upstream GCodeViewer
  /// view_type_items dropdown exactly: fixed order from update_by_mode
  /// (GCodeViewer.cpp:892-901), display strings from get_view_type_string
  /// (GCodeViewer.cpp:59-84). Upstream hides Tool (commented out,
  /// GCodeViewer.cpp:902-904) and keeps FilamentId internal-only (appended
  /// after the string table is built, GCodeViewer.cpp:911). The trailing
  /// entries are retained render capabilities without an upstream dropdown
  /// row; setViewModeIndex() still accepts them so the recolor/legend
  /// branches stay reachable and testable.
  enum EViewType
  {
    VT_LineType = 0,     // FeatureType: per-role colors
    VT_Filament = 1,     // ColorPrint: per-extruder palette
    VT_Speed = 2,        // Feedrate: gradient on feedrate
    VT_Height = 3,       // Height: gradient on layer height
    VT_Width = 4,        // Width: gradient on line width
    VT_Flow = 5,         // VolumetricRate: gradient on volumetric rate
    VT_LayerTime = 6,    // LayerTime: gradient on layer time
    VT_LayerTimeLog = 7, // LayerTimeLog: gradient on log(layer time)
    VT_FanSpeed = 8,     // FanSpeed: gradient on fan speed
    VT_Temperature = 9,  // Temperature: gradient on temperature
    // Internal-capability tail -- not listed by viewModes().
    VT_Summary = 10,         // statistics only, no gradient legend
    VT_ActualSpeed = 11,     // gradient on actual speed (M220 factor)
    VT_Acceleration = 12,    // gradient on acceleration (M204)
    VT_Jerk = 13,            // gradient on jerk (M205)
    VT_ActualFlow = 14,      // gradient on actual flow (M221 factor)
    VT_PressureAdvance = 15, // gradient on pressure advance (M900)
    VT_Tool = 16,            // per-extruder palette (upstream Tool, hidden)
    VT_FilamentId = 17,      // hidden diagnostic pseudo-color {id, role, id}
    VT_ModeCount = 18        // dropdown rows + internal capability tail
  };
  Q_ENUM(EViewType)
  /// Dropdown names for the 10 upstream-visible modes only (row index equals
  /// the EViewType value). Internal capabilities past VT_Temperature are
  /// deliberately absent from this list.
  QStringList viewModes() const;
  int viewModeIndex() const { return viewModeIndex_; }
  bool currentViewModeAvailable() const;
  QString currentViewModeStatus() const;
  Q_INVOKABLE bool viewModeAvailable(int index) const;
  Q_INVOKABLE QString viewModeStatusText(int index) const;
  bool roleVisibilityAvailable() const;
  bool extruderVisibilityAvailable() const;
  bool moveVisibilityAvailable() const;
  bool travelVisibilityAvailable() const;
  bool stealthMode() const { return stealthMode_; }
  Q_INVOKABLE void setStealthMode(bool enabled);
  bool showTravelMoves() const { return showTravelMoves_; }
  Q_INVOKABLE void setShowTravelMoves(bool enabled);
  /// Phase 237 (VIEW-01): G-code window visibility (see the Q_PROPERTY).
  bool showGcodeWindow() const { return showGcodeWindow_; }
  Q_INVOKABLE void setShowGcodeWindow(bool enabled);
  bool showBed() const { return showBed_; }
  Q_INVOKABLE void setShowBed(bool enabled);
  // Batch 3A: ghost-shell visibility (see the Q_PROPERTY block).
  bool showShells() const { return showShells_; }
  Q_INVOKABLE void setShowShells(bool enabled);
  bool showMarker() const { return showMarker_; }
  Q_INVOKABLE void setShowMarker(bool enabled);
  // Phase 238 (PREV-03): move-type visibility (see the Q_PROPERTY block).
  bool showRetractMoves() const { return showRetractMoves_; }
  Q_INVOKABLE void setShowRetractMoves(bool enabled);
  bool showUnretractMoves() const { return showUnretractMoves_; }
  Q_INVOKABLE void setShowUnretractMoves(bool enabled);
  bool showWipeMoves() const { return showWipeMoves_; }
  Q_INVOKABLE void setShowWipeMoves(bool enabled);
  bool showSeamMarks() const { return showSeamMarks_; }
  Q_INVOKABLE void setShowSeamMarks(bool enabled);
  // ToolChanges legend toggle (see the Q_PROPERTY block).
  bool showToolChanges() const { return showToolChanges_; }
  Q_INVOKABLE void setShowToolChanges(bool enabled);
  /// Phase 238 (PREV-03): canonical move kinds aligned with the upstream
  /// GCodeProcessor::EMoveType classification relevant to preview
  /// (GCodeProcessor.cpp:2954-2968): 0=Extrude, 1=Travel, 2=Retract,
  /// 3=Unretract, 4=Wipe, 5=Seam.
  enum MoveKind { KindExtrude = 0, KindTravel = 1, KindRetract = 2, KindUnretract = 3, KindWipe = 4, KindSeam = 5, KindToolChange = 6 };
  Q_ENUM(MoveKind)
  /// Phase 238 (PREV-03): parsed segment count of a MoveKind (regression
  /// anchor for the retract/unretract/wipe/seam parser paths).
  Q_INVOKABLE int moveCountOfKind(int kind) const;
  /// Phase 238 (PREV-05): filament split rows for the stats panel QML.
  QVariantList filamentSplit() const;
  /// Phase 238 (PREV-05): total extruded grams (cost test anchor).
  Q_INVOKABLE double filamentUsedGrams() const;
  /// Phase 238 (PREV-05): stealth heuristic flag (see the Q_PROPERTY).
  bool stealthTimeEstimated() const;
  /// Phase 238 (PREV-05): filament price per kg in use (see the Q_PROPERTY).
  double filamentPricePerKg() const;
  /// Phase 238 (PREV-06): per-extruder legend rows (see the Q_PROPERTY).
  QVariantList mixedRecipeRows() const;
  QVariantList extruderVisibilities() const;
  /// Phase 238 (PREV-06): per-extruder visibility state (upstream
  /// m_tool_visibles, applied in the Filament/ColorPrint view only --
  /// GCodeViewer.cpp:3337).
  Q_INVOKABLE bool isExtruderVisible(int extruderId) const;
  Q_INVOKABLE void toggleExtruderVisibility(int extruderId);
  bool hasToolPosition() const { return hasToolPosition_; }
  double toolX() const { return toolX_; }
  double toolY() const { return toolY_; }
  double toolZ() const { return toolZ_; }
  double toolFeedrate() const { return toolFeedrate_; }
  double toolFanSpeed() const { return toolFanSpeed_; }
  double toolTemperature() const { return toolTemperature_; }
  double toolWidth() const { return toolWidth_; }
  double toolLayerTime() const { return toolLayerTime_; }
  double toolAcceleration() const { return toolAcceleration_; }
  int toolExtruderId() const { return toolExtruderId_; }
  int toolLayer() const { return toolLayer_; }
  int toolMoveIndex() const { return toolMoveIndex_; }
  bool toolIsExtrusion() const { return toolIsExtrusion_; }
  int toolKind() const { return toolKind_; }
  const QString &toolTypeText() const { return toolTypeText_; }
  const QString &toolLineTypeText() const { return toolLineTypeText_; }
  double toolHeight() const { return toolHeight_; }
  double toolLength() const { return toolLength_; }
  double toolFlowRate() const { return toolFlowRate_; }
  double toolJerk() const { return toolJerk_; }
  double toolPressureAdvance() const { return toolPressureAdvance_; }
  const QString &toolEstimatedTime() const { return toolEstimatedTime_; }
  double toolMoveTimeSecs() const { return toolMoveTimeSecs_; }
  const QString &toolDetailText() const { return toolDetailText_; }
  bool toolActualSpeedExist() const { return toolActualSpeedExist_; }
  QVariantList toolActualSpeedProfile() const { return toolActualSpeedProfile_; }
  double toolActualSpeedYMin() const { return toolActualSpeedYMin_; }
  double toolActualSpeedYMax() const { return toolActualSpeedYMax_; }

  Q_INVOKABLE void setLayerRange(int minLayer, int maxLayer);
  /// Toggle one-layer mode, aligned with upstream IMSlider::switch_one_layer_mode.
  Q_INVOKABLE void setSingleLayer(bool enabled);
  /// Apply a wheel step to the selected layer handle, matching IMSlider::on_mouse_wheel.
  Q_INVOKABLE void wheelLayer(int delta, bool accelerated = false, bool lowerHandle = false);
  /// Jump to a 1-indexed layer, aligned with upstream IMSlider::do_go_to_layer.
  Q_INVOKABLE void jumpToLayer(int oneIndexedLayer);
  /// Move the full layer range, aligned with upstream IMSlider mouse-wheel behavior.
  Q_INVOKABLE void moveLayerRange(int delta);
  Q_INVOKABLE void setCurrentMove(int move);
  Q_INVOKABLE bool seekGcodeMove(int line, int move);
  Q_INVOKABLE void stepCurrentMove(int delta);
  Q_INVOKABLE void playAnimation();
  Q_INVOKABLE void pauseAnimation();
  Q_INVOKABLE void togglePlayPause();
  /// 上游无时间轴播放，OWzx 增强：set the playback speed multiplier
  /// (clamped to [0.25, 8]); the play timer interval is recomputed to
  /// baseInterval/speed immediately, taking effect mid-playback.
  void setPlaybackSpeed(double speed);
  /// Accepts the full EViewType range [0, VT_ModeCount). The QML combo only
  /// produces the 10 upstream dropdown rows, while the internal capability
  /// tail stays addressable for tests and future callers. Clamps, then
  /// recolors and repacks the segment payload.
  Q_INVOKABLE void setViewModeIndex(int index);

  /// Map an upstream ;TYPE: display string to its canonical libvgcode
  /// EGCodeExtrusionRole index (0..19). Travel/unrecognized -> 0 (None).
  /// Source strings: libslic3r/ExtrusionEntity.cpp:583-608 (role_to_string).
  /// Target indices:  libvgcode/include/Types.hpp:131-157 (EGCodeExtrusionRole).
  /// The two enums DIVERGE past index 6 -- this maps the string DIRECTLY to the
  /// libvgcode index, never via the libslic3r integer (55-RESEARCH Pitfall 6).
  Q_INVOKABLE int roleForType(const QString &type) const;
  /// Return the canonical libvgcode color for a role index (normalized RGB),
  /// sourced from upstream DEFAULT_EXTRUSION_ROLES_COLORS @ ViewerImpl.cpp:283.
  Q_INVOKABLE QColor roleColor(int roleIndex) const;
  /// Per-role extrusion visibility state (canonical libvgcode index 0..19).
  Q_INVOKABLE bool isRoleVisible(int roleIndex) const;
  /// Toggle a role's visibility. Render-side only: emits stateChanged() and does
  /// NOT call recolorAndPackSegments() (Phase 41 interaction-stability invariant).
  Q_INVOKABLE void toggleRoleVisibility(int roleIndex);
  /// QML-facing list of {roleIndex,label,color,visible} rows for the visibility
  /// filter Repeater (ascending canonical index; None(0) and Custom(14) hidden).
  QVariantList roleVisibilities() const;
  /// Dense 20-bool mask (canonical libvgcode index 0..19) for the renderer.
  QVariantList roleVisibilityMask() const;

  /// Tick code management (aligned with upstream TickCode/TickCodeInfo)
  Q_INVOKABLE void addPauseAtLayer(int layer);
  Q_INVOKABLE void addCustomGcodeAtLayer(int layer, const QString& gcode);
  Q_INVOKABLE void removeTickAtLayer(int layer);
  Q_INVOKABLE void editCustomGcodeAtLayer(int layer, const QString& newGcode);
  Q_INVOKABLE void addFilamentChangeAtLayer(int layer, int extruderId);
  /// Phase 238 (PREV-04): edit the extruder of an EXISTING ToolChange tick
  /// in place (upstream edit menu re-picks the filament of a ToolChange tick,
  /// IMSlider.cpp:1414-1424) instead of delete+re-add.
  Q_INVOKABLE void editFilamentChangeAtLayer(int layer, int extruderId);
  // Phase 119 (TICK-04): close the 5-type coverage gap. addColorChangeAtLayer
  // stores type=ColorChange with the user's extruder + color; addTemplateAtLayer
  // stores type=Template (an upstream "save current state" anchor). Both follow
  // the Phase 118 dedup + sort + emit + writeTicksToModel pattern.
  Q_INVOKABLE void addColorChangeAtLayer(int layer, int extruder, const QString& color);
  Q_INVOKABLE void editColorChangeAtLayer(int layer, int extruder, const QString& color);
  Q_INVOKABLE void addTemplateAtLayer(int layer);
  // Phase 119 (TICK-05): drag-to-relocate. Moves the tick at fromLayer to
  // toLayer (re-sorts + re-emits + writeTicksToModel). Returns false when the
  // source tick is missing or the target layer is already occupied (caller --
  // PreviewLayerRail.qml -- snaps the delegate back on false). Mirrors upstream
  // IMSlider tick drag (on_mouse_drag / render_tick_on_mouse_pos).
  Q_INVOKABLE bool moveTick(int fromLayer, int toLayer);
  Q_INVOKABLE QVariantMap tickAtLayer(int layer) const;
  Q_INVOKABLE void clearAllTicks();
  QVariantList tickMarks() const;
  int tickMarkCount() const;
  /// Batch 4A (rail polish): the vertical rail's color-band segment list
  /// (see the Q_PROPERTY comment).
  QVariantList layerRailBands() const;
  /// Batch 4A (rail polish): the persistent handle badge text —
  /// "L<layer> · <Z> mm" (or `<Z> in` when `units` == 1, the
  /// SettingsViewModel imperial mode), matching upstream IMSlider::get_label
  /// ltHeightWithLayer (IMSlider.cpp:1773-1781) as a one-line compact
  /// callout. `units` comes from the page's SettingsViewModel (0=metric,
  /// 1=imperial). Empty when no preview is active or the layer is out of
  /// range.
  Q_INVOKABLE QString layerRailBadgeText(int layer, int units = 0) const;

signals:
  // Fine-grained orthogonal notification channels (Phase B): high-frequency
  // scrub/playback updates never wake heavy geometry, statistics, or view-option bindings.
  void sliceLifecycleChanged();
  void progressChanged();
  void previewGeometryChanged();
  void layerRangeChanged();
  void cursorChanged();
  void playbackChanged();
  void statisticsAndLegendChanged();
  void viewOptionsChanged();
  void gcodeWindowChanged();
  void tickMarksChanged();
  void layerRailBandsChanged();
  void layerTimesChanged();
  void extruderRowsChanged();
  void configuredToolsChanged();
  void toolpathsExportChanged();
  /// Fired by locateConflict(): the two conflicted object names (name1 empty
  /// for the wipe-tower case). The page shell resolves them via
  /// EditorViewModel::selectObjectsByNames and switches to the Prepare tab.
  void conflictLocateRequested(const QString &name1, const QString &name2);

private:
  void emitAllPreviewSignals();
  void resetPreviewState(bool replacingPackage = false);
  void refreshConfiguredTools();
  const QStringList &previewExtruderColors() const;
  void applyPlaybackInterval();
  int playbackRangeStart() const;
  int playbackRangeEndExclusive() const;
  int playbackRangeLastPlayable() const;
  void clampMoveToPlaybackRange();
  // Legend rebuild cache: the gradient ranges are print-wide (upstream
  // update_color_ranges caches on settings, ViewerImpl.cpp:2122), so layer
  // scrubs reuse the previous legend instead of re-scanning every segment.
  void refreshLegend(int mode, float minV, float maxV);
  quint64 legendCacheKey(int mode, float minV, float maxV) const;
  std::shared_ptr<OWzx::PreviewRenderPackage> buildFilePackage(
      const QString &path, QPointF plateOrigin = {}) const;
  bool applyPreviewPackage(
      const std::shared_ptr<const OWzx::PreviewRenderPackage> &pkg,
      const std::shared_ptr<const OWzx::PreviewSourceIndex> &cachedSourceIndex = {},
      const QString &overrideEstimatedTime = {},
      bool external = false);
  void startAsyncSourceIndex(const std::shared_ptr<const OWzx::PreviewRenderPackage> &pkg);
  void startFileLoad(const QString &path, QPointF origin, const std::shared_ptr<std::atomic_bool> &cancel,
                     std::function<void(std::shared_ptr<OWzx::PreviewRenderPackage>)> done);
  OWzx::PreviewPackOptions currentPackOptions(bool fullColor, const QStringList &palette) const;
  void syncPreferredPackOptionsToService();
  void syncPreviewWithActiveResult();
  void recolorAndPackSegments(bool fullColor = false);
  void buildLegendItems(int mode, float minV, float maxV);
  QVariantMap legendItem(const QString &label, const QString &color, int count) const;
  void updateToolPositionData();
  void rebuildGcodeLineWindow();
  void buildRoleTimeBreakdown(const QHash<QString, double> &roleTimeAccum);
  void writeTicksToModel();

  const OWzx::PreviewRenderPackage::Segments &activeSegments() const;
  const std::vector<float> &activeMoveAccumulatedTime() const;
  // Per-layer time table of the ACTIVE time mode (stealth when enabled and
  // the package carries a silent dataset, upstream m_layers times[mode]).
  QVector<float> activeLayerTimes() const;
  QHash<int, double> activeRoleTimeByIndex() const;

  OWzx::PreviewViewState buildPreviewViewState(bool fullColor, float minV, float maxV) const;
  void publishCurrentPreviewToStore();

  ProjectService *projectService_ = nullptr;
  SliceService *sliceService_ = nullptr;
  QPointer<UndoRedoManager> undoManager_;
  QPointer<ConfigViewModel> configViewModel_;
  QStringList configuredPalette_;
  QList<int> configuredToolIds_;
  QStringList externalPalette_;
  class ToolChangeBands;
  ToolChangeBands *toolChangeBands_ = nullptr;
  OWzx::SceneRenderStore *m_sceneRenderStore = nullptr;

  // Phase B: immutable geometry/statistics snapshot shared by reference with
  // SliceService's PlatePreviewCache (zero copy on handoff and plate switches).
  std::shared_ptr<const OWzx::PreviewRenderPackage> activePackage_;
  std::shared_ptr<const OWzx::PreviewSourceIndex> activeSourceIndex_;

  QString estimatedTime_ = QStringLiteral("--:--:--");
  int layerCount_ = 0;
  int currentLayerMin_ = 0;
  int currentLayerMax_ = 0;
  bool singleLayer_ = false;
  int moveCount_ = 0;
  int currentMove_ = 0;
  mutable QByteArray gcodePreviewData_;
  mutable bool gcv1Dirty_ = false;
  quint64 m_lastLegendKey = 0;
  bool m_lastPackFullColor = true;
  bool hasRenderablePreview_ = false;
  bool externalGcodeReadOnly_ = false;
  OWzx::PreviewViewState m_lastViewState;
  QVariantList legendItems_;
  int m_legendType = 0;
  QString m_legendGradTitle;
  QString m_legendGradMinLabel;
  QString m_legendGradMaxLabel;
  QString m_legendGradMinColor;
  QString m_legendGradMaxColor;
  QVariantList m_legendGradientStops;
  QVariantList m_legendRoleColumns;
  bool m_topLayerOnly = true;
  bool m_suppressTopLayerRecolor = false;
  bool m_dimPreviousLayers = false;
  QString totalTime_ = QStringLiteral("--:--:--");
  QString filamentUsed_ = QStringLiteral("--");
  QString filamentWeight_ = QStringLiteral("--");
  int extrudeMoveCount_ = 0;
  int travelMoveCount_ = 0;
  int toolChangeCount_ = 0;
  QString avgSpeed_ = QStringLiteral("--");
  QString estimatedCost_ = QStringLiteral("--");
  bool hasConflict_ = false;
  QString conflictObjectName1_;
  QString conflictObjectName2_;
  double conflictHeightMm_ = 0.0;
  int conflictLayer_ = -1;
  bool toolpathsContainedInBed_ = true;
  int gcodeLineCount_ = 0;
  int currentGcodeLine_ = 0;
  int currentGcodeRowIndex_ = -1;
  QVariantList gcodeLines_;

  struct RoleTimeEntry
  {
    int roleIndex = -1;
    QString name;
    double timeSecs = 0.0;
  };
  const QList<RoleTimeEntry> &activeRoleTimes() const;
  QList<RoleTimeEntry> m_roleTimes;
  QList<RoleTimeEntry> m_roleTimesStealth;

  int viewModeIndex_ = 0;
  QList<OWzx::TickCode> tickMarks_;
  bool stealthMode_ = false;
  bool showTravelMoves_ = false;
  bool showGcodeWindow_ = true;
  bool showBed_ = true;
  bool showShells_ = true;
  bool showMarker_ = true;
  bool showRetractMoves_ = false;
  bool showUnretractMoves_ = false;
  bool showWipeMoves_ = false;
  bool showSeamMarks_ = true;
  bool showToolChanges_ = true;
  QTimer *playTimer_ = nullptr;
  double playbackSpeed_ = 1.0;

  std::array<bool, 20> m_roleVisibility{};
  QMap<int, bool> m_extruderVisibility;

  // Tool position data (updated when currentMove changes)
  bool hasToolPosition_ = false;
  double toolX_ = 0;
  double toolY_ = 0;
  double toolZ_ = 0;
  double toolFeedrate_ = 0;
  double toolFanSpeed_ = 0;
  double toolTemperature_ = 0;
  double toolWidth_ = 0;
  double toolLayerTime_ = 0;
  double toolAcceleration_ = 0;
  int toolExtruderId_ = 0;
  int toolLayer_ = 0;
  int toolMoveIndex_ = 0;
  bool toolIsExtrusion_ = false;
  int toolKind_ = 0;
  QString toolTypeText_;
  QString toolLineTypeText_;
  double toolHeight_ = 0;
  double toolLength_ = 0;
  double toolFlowRate_ = 0;
  double toolJerk_ = 0;
  double toolPressureAdvance_ = 0;
  QString toolEstimatedTime_;
  double toolMoveTimeSecs_ = 0;
  QString toolDetailText_;
  bool toolActualSpeedExist_ = false;
  QVariantList toolActualSpeedProfile_;
  double toolActualSpeedYMin_ = 0;
  double toolActualSpeedYMax_ = 0;

  // Direct handoff and async source-index lifecycle bookkeeping.
  // One cold read in flight, one superseding request without allocated geometry.
  bool coldReadRunning_ = false;
  std::function<void()> nextColdRead_;
  quint64 coldResultId_ = 0;
  std::shared_ptr<std::atomic_bool> coldCancel_;
  std::shared_ptr<std::atomic_bool> externalCancel_;
  std::shared_ptr<std::atomic_bool> sourceIndexCancelFlag_;
  QFuture<bool> toolpathsExportFuture_;
  std::shared_ptr<std::atomic_bool> toolpathsExportCancel_;
  bool toolpathsExportRunning_ = false;
  double toolpathsExportProgress_ = 0.0;
  qint64 gcodeTextParseCount_ = 0;
  qint64 previewPackageApplyCount_ = 0;
};
