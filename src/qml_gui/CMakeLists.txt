# ── QML module (S8, 2026-10-14) ──────────────────────────────────────────
# The bare .qrc manifests (qml_pages/qml_dialogs/qml_components) are replaced
# by a real qt_add_qml_module module tree:
#   * qmlcachegen compiles every QML file to bytecode (startup no longer
#     parses QML source),
#   * the module auto-generates qmldir/qmltypes (the handwritten
#     src/qml_gui/qmldir singleton declaration is retired),
#   * qmllint/qmlls tooling targets are created (all_qmllint feeds the
#     canonical verify gate),
#   * relative imports ("import \"..\"" etc.) are replaced by the module
#     URI `import OWzx`.
# This subdirectory CMakeLists exists so QML_FILES are listed relative to the
# module root (main.qml, pages/HomePage.qml, ...): the resource paths become
# :/qml/OWzx/pages/HomePage.qml instead of carrying a src/qml_gui/ prefix.
#
# Resource layout: RESOURCE_PREFIX /qml + URI OWzx puts the module at
# :/qml/OWzx/... — the sibling :/qml/assets, :/qml/data, :/web/chat and
# :/qtquickcontrols2.conf trees keep their historical paths (qml_assets/
# qml_web.qrc stay plain AUTORCC manifests, attached to owzx_qml so the app
# and QmlSmokeTests embed the identical tree from one source of truth).
# The module is attached to a dedicated STATIC library rather than the
# OWzxSlicer exe because QmlSmokeTests (Q14) must embed the exact same
# shipped QML tree, and rather than owzx_app_core because qt_add_qml_module
# does not support OBJECT libraries (Qt6QmlMacros.cmake: "need to reject
# ${target} being an object library as unsupported").
qt_add_library(owzx_qml STATIC)
# Theme is the module singleton (pragma Singleton in the file); the CMake
# source property is the other required half — without it the generated
# qmldir lists Theme as an instantiable type and every Theme.* lookup in
# deferred/style-created components resolves to undefined.
set_source_files_properties(Theme.qml PROPERTIES QT_QML_SINGLETON_TYPE TRUE)
# Phase 5 (2026-10-23): the root document must be a named module type for
# engine->loadFromModule("OWzx", "Main") -- without an explicit source type
# name the generated qmldir omitted main.qml (qmlcachegen still compiles it,
# so the omission only surfaces at load time).
set_source_files_properties(main.qml PROPERTIES QT_QML_SOURCE_TYPENAME Main)
# QTP0004 NEW: emit "prefer :/qml" qmldir files for the module's
# subdirectories (pages/controls/...) so filesystem-loaded QML (the
# --qml-dev flow) resolves subdirectory types from the embedded tree.
qt_policy(SET QTP0004 NEW)
qt_add_qml_module(owzx_qml
    URI OWzx
    VERSION 1.0
    RESOURCE_PREFIX /qml
    NO_PLUGIN
    # Build-dir layout mirrors the URI so qmllint/qmlls resolve the module
    # via import paths (silences the "target path" tooling warning); resource
    # paths inside the binaries are unaffected.
    OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/OWzx
    # C++ QML-facing types owned by the module (S8): BackendContext is the
    # `backend` singleton (moved out of the owzx_app_core OBJECT library,
    # which qt_add_qml_module cannot host); UiSettingsStore is the
    # `appSettings` singleton (formerly a cpp-local class behind a root
    # context property). QML_ELEMENT/QML_SINGLETON here make both statically
    # visible to qmlcachegen/qmllint. The types must live in THIS target:
    # qmltyperegistrar only processes the module target's own metatypes.
    SOURCES
        BackendContext.h
        BackendTypes.h
        BackendContext.cpp
        BackendContextAi.cpp
        BackendContextUpdate.cpp
        BackendRecoveryDiagnostics.cpp
        BackendDialogRouter.cpp
        NotificationViewModel.h
        NotificationViewModel.cpp
        ThemeViewModel.h
        ThemeViewModel.cpp
        UiSettingsStore.h
        TextInkMetrics.h
        TextInkMetrics.cpp
        VibeSurfaceView.h
        VibeSurfaceView.cpp
    QML_FILES
        main.qml
        BBLTopbar.qml
        Theme.qml
        pages/HomePage.qml
        pages/PreparePage.qml
        pages/PreviewPage.qml
        pages/AssemblePage.qml
        pages/Plater.qml
        pages/MonitorPage.qml
        pages/ProjectPage.qml
        pages/CalibrationPage.qml
        pages/MultiMachinePage.qml
        panels/LeftSidebar.qml
        panels/MixedFilamentSection.qml
        panels/DockableSidebar.qml
        panels/ChatSidebar.qml
        panels/LocalModelSettings.qml
        panels/vibe/VibeStage.qml
        panels/vibe/VibeTools.qml
        dialogs/AiEngineDialog.qml
        dialogs/Vibe3DDialog.qml
        dialogs/MultiViewDialog.qml
        # AI chat transcript cards: ChatSidebar delegates each row through a
        # DelegateChooser on the "kind" role, instantiating exactly one of
        # these per row (formerly six hidden card subtrees per row).
        panels/chat/AiMessageBubble.qml
        panels/chat/AiThinkingCard.qml
        panels/chat/AiToolCard.qml
        panels/chat/AiPermissionCard.qml
        panels/chat/AiCadStageCard.qml
        panels/chat/AiLiveActivityBar.qml
        # 打印失败照片排障 flow cards (kind-keyed like the rows above):
        # consent -> structured diagnosis -> slice_doctor parameter gate.
        panels/chat/AiPhotoConsentCard.qml
        panels/chat/AiPhotoDiagnosisCard.qml
        panels/chat/AiSliceDoctorCard.qml
        # 切片医生 Before/After 离线报告卡 (SliceDoctorController payload).
        panels/chat/AiSliceReportCard.qml
        # 切片医生离线报告入口（切片域自包含：视口按钮 + 只读抽屉）。
        panels/SliceDoctorPanel.qml
        panels/CadBuildTimelineBar.qml
        panels/CadParametricCard.qml
        panels/ObjectListPanel.qml
        panels/prepare/PreparePlateDialogs.qml
        panels/prepare/PrepareMultiNozzleMappingSection.qml
        panels/prepare/PrepareFileDialogs.qml
        panels/prepare/PrepareKeyboardHandler.qml
        panels/prepare/PrepareViewportBridge.qml
        panels/prepare/ViewportPaintInput.qml
        panels/prepare/PrepareTransformPanels.qml
        panels/prepare/PrepareCutPanels.qml
        panels/prepare/PreparePaintPanels.qml
        panels/prepare/MixedFilamentHost.qml
        panels/prepare/MixedGradientCurve.qml
        panels/prepare/MixedRatioPicker.qml
        panels/prepare/MixedRecipePane.qml
        panels/prepare/MixedStudyPane.qml
        panels/prepare/PrepareFuzzySkinPanel.qml
        # B5-B: texture-displacement workspace (layer panel + UV editor +
        # view-projected projector overlay).
        panels/prepare/PrepareTextureDisplacementPanel.qml
        panels/prepare/PrepareVariableLayerHeightPanel.qml
        dialogs/TextureUvEditorDialog.qml
        dialogs/CrashRecoveryDialog.qml
        panels/prepare/TextureProjectorOverlay.qml
        panels/prepare/PrepareMeasureAndMeshPanels.qml
        panels/prepare/PrepareEmbossAndTextPanels.qml
        components/NavigatorLabels.qml
        components/SelectPlateRail.qml
        components/SliceProgressPanel.qml
        components/WorkspaceProgress.qml
        components/ErrorToast.qml
        components/CommandPalette.qml
        components/ErrorBanner.qml
        components/CustomGcodeDialog.qml
        components/MoveSlider.qml
        components/PrepareDialogHosts.qml
        components/PreviewLayerRail.qml
        components/Legend.qml
        components/VisibilityFilter.qml
        components/StatsPanel.qml
        components/ToolPositionTooltip.qml
        components/NotificationCenter.qml
        components/ModeSwitch.qml
        components/OptionLineFields.qml
        components/OptionRow.qml
        components/GLToolbars.qml
        components/PrepareContextMenus.qml
        controls/CxBadge.qml
        controls/CxButton.qml
        controls/CxBusyIndicator.qml
        controls/CxComboBox.qml
        controls/CxEmptyState.qml
        controls/CxTextField.qml
        controls/CxSlider.qml
        controls/CxCheckBox.qml
        controls/CxSpinBox.qml
        controls/CxIconButton.qml
        controls/CxNumericEdit.qml
        controls/CxStepButton.qml
        controls/CxSwitch.qml
        controls/CxDialog.qml
        controls/CxDialogHost.qml
        controls/CxPopup.qml
        controls/CxMenu.qml
        controls/CxMenuItem.qml
        controls/CxScrollView.qml
        controls/CxProgressBar.qml
        controls/CxTextArea.qml
        dialogs/PrintDialog.qml
        dialogs/CalibrationDialog.qml
        dialogs/CaliHistoryDialog.qml
        dialogs/AboutDialog.qml
        dialogs/CrealityLoginDialog.qml
        dialogs/CloudDownloadDialog.qml
        panels/ModelLibraryPanel.qml
        # feature/monitor-embedded-webui (AJ): embedded printer WebUI console
        # (Fluidd / Mainsail / Moonraker / OctoPrint). QtWebEngine import lives
        # HERE and only here on the device page — MonitorPage reaches it via a
        # source-URL Loader, so WebEngine-less builds / offscreen tests never
        # parse this file.
        panels/MonitorWebUiPanel.qml
        dialogs/ConfigWizardDialog.qml
        dialogs/BedShapeDialog.qml
        dialogs/EditGCodeDialog.qml
        dialogs/AccessCodeInputDialog.qml
        dialogs/PluginsConfigDialog.qml
        dialogs/DependencyChecklistDialog.qml
        dialogs/AMSSettingsDialog.qml
        dialogs/FirmwareDialog.qml
        dialogs/WipeTowerDialog.qml
        dialogs/PrintHostDialog.qml
        # 5.2 Print Host batch B: the send + queue dialogs (D2 dispatch and
        # the global Ctrl+J queue entry).
        dialogs/SendToHostDialog.qml
        dialogs/PrintHostQueueDialog.qml
        dialogs/PluginManagerDialog.qml
        dialogs/EnableLiteModeDialog.qml
        dialogs/KBShortcutsDialog.qml
        dialogs/PreferencesDialog.qml
        dialogs/SavePresetDialog.qml
        dialogs/CreatePresetsDialog.qml
        dialogs/UnsavedChangesDialog.qml
        dialogs/NewProjectPresetDialog.qml
        dialogs/PresetDiffDialog.qml
        dialogs/ConfirmDialog.qml
        dialogs/LayerHeightLimitDialog.qml
        dialogs/SelectionSettingsDialog.qml
        dialogs/ObjectLayersDialog.qml
        dialogs/ExportPresetBundleDialog.qml
        dialogs/PrimitiveSizeDialog.qml
        dialogs/CloneDialog.qml
        dialogs/FilamentGroupPopup.qml
        dialogs/SettingsDialog.qml
        dialogs/NetworkTestDialog.qml
        dialogs/TroubleshootDialog.qml
        dialogs/SelectMachineDialog.qml
        dialogs/SingleChoiceDialog.qml
        dialogs/RecenterDialog.qml
        dialogs/StepMeshDialog.qml
        dialogs/MultipartPromptDialog.qml
        dialogs/FileArchiveDialog.qml
        dialogs/ObjColorDialog.qml
        dialogs/SysInfoDialog.qml
        # v2.5.3 B4 (混色): virtual mixed-filament editor (upstream
        # MixedFilamentDialog.{hpp,cpp} workflow).
        dialogs/MixedFilamentDialog.qml
)
# NOTE: qml_assets.qrc / qml_web.qrc (the non-QML :/qml/assets, :/qml/data,
# :/web/chat and :/qtquickcontrols2.conf trees) deliberately stay plain
# AUTORCC manifests of the CONSUMING executables (OWzxSlicer, QmlSmokeTests),
# not sources of this static library: a static archive drops unreferenced
# resource TUs, and the qrc registration objects have no incoming symbol
# references (verified 2026-10-14 — the conf/fonts/icons vanished from the
# linked test exe while the module's own resources survived via qmlcache).
target_link_libraries(owzx_qml PRIVATE
    Qt6::Qml Qt6::Quick
    # QtQuick.Shapes (2026-10-23 phase 2): BedShapeDialog bed preview,
    # CxMenuItem submenu chevron and PluginManagerDialog checkbox glyphs
    # dropped their Context2D Canvases (FB-R7-08 roundRect TypeError).
    Qt6::QuickShapes
    # BackendContext.cpp compiles against the whole viewmodel/service surface;
    # the OBJECT library's usage requirements (includes, HAS_LIBSLIC3R, Qt
    # modules) feed this target's compilation and its objects ride the link
    # closure of every owzx_qml consumer.
    owzx_app_core
)

# ── qmllint ratchet gate (Qt 6.12 modernization plan phase 1, 2026-10-23) ──
# The auto-generated owzx_qml_qmllint_json target lints every QML file of the
# module into one JSON report. The gate re-checks that report against
# docs/qmllint-baseline/allowed.json (per file+category counts) and fails on
# any NEW warning; syntax errors fail unconditionally. Not wired into `all`
# (1285 stock warnings from the pre-gate era are ratcheted, not blocking) --
# run `ninja owzx_qml_lint_gate` in canonical verify, or standalone after
# owzx_qml_qmllint_json.
find_package(Python3 COMPONENTS Interpreter QUIET)
if(Python3_Interpreter_FOUND)
    add_custom_target(owzx_qml_lint_gate
        COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_SOURCE_DIR}/tools/qmllint_gate.py
                --json ${CMAKE_BINARY_DIR}/owzx_qml_qmllint.json
                --allowlist ${CMAKE_SOURCE_DIR}/docs/qmllint-baseline/allowed.json
        DEPENDS owzx_qml_qmllint_json
        WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
        COMMENT "qmllint ratchet gate (docs/qmllint-baseline/allowed.json)"
        VERBATIM)
else()
    message(WARNING "Python3 not found: owzx_qml_lint_gate target unavailable")
endif()
