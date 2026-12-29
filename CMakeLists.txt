cmake_minimum_required(VERSION 3.16)

# ── CRT 运行库：使用 /MD（动态CRT）匹配 Qt、TBB、Boost deps ────────────
cmake_policy(SET CMP0091 NEW)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")

# ── 预编译依赖库路径（来自 E:\ai\3D-Printer\deps\build） ─────────────────
set(DEPS_PREFIX "E:/ai/3D-Printer/deps/build/OrcaSlicer_dep/usr/local"
    CACHE PATH "Pre-built dependencies prefix from upstream OrcaSlicer build")
set(OWZX_UPSTREAM_ROOT "${CMAKE_SOURCE_DIR}/third_party/OrcaSlicer"
    CACHE PATH "Upstream OrcaSlicer source checkout")
file(TO_CMAKE_PATH "${OWZX_UPSTREAM_ROOT}" OWZX_UPSTREAM_ROOT)

# 将预编译依赖加入 CMAKE_PREFIX_PATH
list(APPEND CMAKE_PREFIX_PATH
    "${DEPS_PREFIX}"
    "${DEPS_PREFIX}/lib/cmake"
    "${DEPS_PREFIX}/share/cmake"
)

# Eigen3 from vcpkg (header-only, not in DEPS_PREFIX)
set(VCPKG_INSTALLED_DIR "E:/vcpkg/installed/x64-windows" CACHE PATH "vcpkg installed packages")
if(EXISTS "${VCPKG_INSTALLED_DIR}/share/eigen3/Eigen3Config.cmake")
    list(APPEND CMAKE_PREFIX_PATH "${VCPKG_INSTALLED_DIR}/share")
endif()
set(VCPKG_STATIC_MD_INSTALLED_DIR "E:/vcpkg/installed/x64-windows-static-md" CACHE PATH "vcpkg static-md installed packages")
set(PAHO_MQTT_PREFIX "" CACHE PATH "Paho MQTT C dependency prefix")

project(OWzxSlicer LANGUAGES C CXX)
if(APPLE)
    enable_language(OBJCXX)
endif()
# The authoritative app version. mac-release.yml injects the release tag
# here (-DOWZX_VERSION=<numeric tag>); everything version-bearing derives
# from this one value: buildinfo.h (OWZX_VERSION), libslic3r_version.h
# (SoftFever_VERSION, derived in cmake/BuildLibslic3rFromSource.cmake), the
# GUI/CLI reported version, the update comparison baseline and the macOS
# bundle CFBundleVersion/ShortVersionString. Regular local builds keep the
# dev default below.
if(NOT DEFINED OWZX_VERSION)
    set(OWZX_VERSION "2.4.0-dev")
endif()
if(NOT OWZX_VERSION MATCHES "^[0-9]+[.][0-9]+([.][0-9]+)?([.][0-9]+)?(-[A-Za-z0-9]+)?([+][A-Za-z0-9]+)?$")
    message(FATAL_ERROR
        "OWZX_VERSION must look like MAJOR.MINOR[.PATCH[.BUILD]][-suffix][+metadata], got "
        "'${OWZX_VERSION}'")
endif()

# Q5 (audit 2026-10-10 ④): the OWZX_QML_GUI option is gone. The QML-first GUI
# is the only build path; the pre-QML Qt Widgets layer it gated
# (src/main.cpp, MainWindow, src/pages, src/theme) was deleted with it —
# link-dead in the ON branch (CrashHandlerWin lives in owzx_app_core only)
# and unbuildable in the OFF branch since 2026-03.
option(ENABLE_VISUAL_REGRESSION "Enable visual regression tests" ON)
option(ENABLE_COVERAGE "Enable compiler coverage instrumentation" OFF)
option(BUILD_LIBSLIC3R "Build libslic3r backend (3MF loading etc.)" ON)
option(BUILD_CLI "Build headless CLI executable (owzx-cli)" OFF)
option(OWZX_RENDER_BENCH "Build experimental Qt RHI render benchmark" OFF)

# ── Build speed (2026-09-05) ─────────────────────────────────────────────
# Match the pinned OrcaSlicer C++17 lambda semantics in all cl.exe targets.
# The legacy MSVC parser rejects uncaptured local constexpr uses (C3493).
if(CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
    if(MSVC_VERSION LESS 1928)
        message(FATAL_ERROR "MSVC 19.28 (VS 2019 16.8) or newer is required for /Zc:lambda")
    endif()
    add_compile_options("$<$<COMPILE_LANGUAGE:CXX>:/Zc:lambda>")
endif()

if(MSVC)
    # Standalone viewport tests compile the same rendering sources without
    # inheriting libslic3r's definitions. Enable CRT math constants uniformly.
    add_compile_definitions(_USE_MATH_DEFINES)
    cmake_host_system_information(RESULT OWZX_CPU_COUNT QUERY NUMBER_OF_LOGICAL_CORES)
    if(NOT OWZX_CPU_COUNT GREATER 1)
        set(OWZX_CPU_COUNT 8)
    endif()
    add_link_options("/CGTHREADS:${OWZX_CPU_COUNT}")
    # Linking several independent QtTest executables with the engine can
    # exhaust commit even after compilation has finished (MSVC LNK1102).
    # Limit concurrent links without throttling small QML compilation jobs.
    if(CMAKE_GENERATOR MATCHES "^Ninja" AND NOT DEFINED CMAKE_JOB_POOL_LINK)
        set(OWZX_LINK_JOBS 2 CACHE STRING "Concurrent MSVC links in the Ninja build")
        if(NOT OWZX_LINK_JOBS MATCHES "^[1-9][0-9]*$")
            message(FATAL_ERROR "OWZX_LINK_JOBS must be a positive integer")
        endif()
        set_property(GLOBAL APPEND PROPERTY JOB_POOLS owzx_link=${OWZX_LINK_JOBS})
        set(CMAKE_JOB_POOL_LINK owzx_link)
    endif()
endif()
# Full PDBs cost ~1.1 GB per link AND a large slice of link time writing them
# to a nearly-full disk. Default OFF — the QtTest gates don't symbolicate
# crash dumps; turn ON when a symbolicated crash dump is actually needed.
option(OWZX_ENABLE_PDB "Emit a full PDB for OWzxSlicer.exe (slow link, ~1.1 GB disk)" OFF)
# OWZX-ASAN (diagnostics): instrument owzx_app_core + OWzxSlicer with
# AddressSanitizer so heap-corruption reports land at the culprit access
# (use-after-free / overflow) instead of crashing later at a victim
# allocation. User-mode — no admin/PageHeap/gflags needed. Qt6 DLLs stay
# uninstrumented (interop supported; only uninstrumented frames lose
# checking). Pair with OWZX_ENABLE_PDB=ON for symbolized reports. implies
# a full rebuild of the instrumented targets; ~2x runtime cost.
option(OWZX_ENABLE_ASAN "Build owzx_app_core + OWzxSlicer with AddressSanitizer (diagnostics only)" OFF)
# QML hot reload (2026-10-18, Qt 6.12): compile the QML debug service enabler
# into OWzxSlicer so `qmlpreview` can attach and hot-patch QML without a
# restart — trivial diffs patch in place, keeping C++ singletons and the
# RHI viewport alive. Arms a debug-server hook; dev builds only. CI release
# builds must pass =OFF (debug port must not ship).
option(OWZX_QML_HOT_RELOAD "Compile in the QML debug service for qmlpreview hot reload (dev only; opens a debug port)" ON)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
set(CMAKE_AUTOUIC ON)

include(CTest)

# Build libslic3r backend (mandatory; non-engine stub builds are retired).
if(NOT BUILD_LIBSLIC3R)
    message(FATAL_ERROR "BUILD_LIBSLIC3R=ON is required; stub/no-engine builds are retired.")
endif()
option(LIBSLIC3R_FROM_SOURCE "Build libslic3r from source (fixes static init crash from CRT mismatch with pre-built libs)" ON)
if(LIBSLIC3R_FROM_SOURCE)
    message(STATUS "=== Building libslic3r FROM SOURCE ===")
    # The submodule is a pristine upstream checkout; the OWzx compat
    # series (patches/orcaslicer/*.patch) lands on its working tree at
    # configure time, before the from-source build reads its sources.
    include("${CMAKE_SOURCE_DIR}/cmake/ApplyOrcaSlicerPatches.cmake")
    include("${CMAKE_SOURCE_DIR}/cmake/BuildLibslic3rFromSource.cmake")
else()
    message(STATUS "=== Importing pre-built libslic3r ===")
    include("${CMAKE_SOURCE_DIR}/cmake/BuildLibslic3r.cmake")
endif()

find_package(Qt6 REQUIRED COMPONENTS Qml Quick QuickControls2 LinguistTools OpenGL Concurrent Test Gui GuiPrivate ShaderTools Svg QuickShapes WebSockets)

option(OWZX_ENABLE_WEBENGINE "Enable optional QtWebEngineQuick for Creality Cloud model library and login panels" ON)
set(OWZX_WEBENGINE_FOUND FALSE)
if(OWZX_ENABLE_WEBENGINE)
    find_package(Qt6 QUIET COMPONENTS WebEngineQuick WebChannel)
    if(Qt6WebEngineQuick_FOUND AND Qt6WebChannel_FOUND)
        set(OWZX_WEBENGINE_FOUND TRUE)
        message(STATUS "OWzx: QtWebEngineQuick + QtWebChannel enabled for optional Creality Cloud panels")
    else()
        message(STATUS "OWzx: QtWebEngineQuick/QtWebChannel not found; building without embedded browser panels")
    endif()
else()
    message(STATUS "OWzx: QtWebEngineQuick disabled by OWZX_ENABLE_WEBENGINE=OFF")
endif()

    # ── 共享源码 OBJECT 库（主程序和测试共用） ────────────────────────────
    # S8 (2026-10-14): BackendContext.cpp/.h moved OUT of this object library
    # into the owzx_qml QML module target (src/qml_gui/CMakeLists.txt) so its
    # QML_SINGLETON registration is statically visible to qmlcachegen/qmllint
    # (qmltyperegistrar only processes the module target's own sources; an
    # OBJECT library cannot host a qt_add_qml_module). Consumers that need the
    # BackendContext symbols link owzx_qml transitively.
    add_library(owzx_app_core OBJECT
        src/nanosvg_impl.cpp
        src/core/viewmodels/AiMessageDecorate.cpp
        src/core/viewmodels/AiMessageDecorate.h
        src/core/services/SliceService.cpp
        src/core/services/SliceService.h
        src/core/services/SliceDataCache.h
        src/core/services/PreviewRenderPackage.cpp
        src/core/services/PreviewRenderPackage.h
        src/core/services/SliceConfigBuilder.cpp
        src/core/services/SliceConfigBuilder.h
        src/core/services/FilamentLedger.h
        src/core/services/SliceArtifactExtractor.cpp
        src/core/services/SliceArtifactExtractor.h
        # Multi-nozzle batch A: printer capability snapshot + filament
        # assignment/validation helper (upstream MultiNozzleUtils dialect layer).
        src/core/services/MultiNozzleService.cpp
        src/core/services/MultiNozzleService.h
        src/core/model/SliceOutputChecks.h
        src/core/services/ExportDestination.cpp
        src/core/services/ExportDestination.h
        src/core/services/GCodeExportService.cpp
        src/core/services/GCodeExportService.h
        # Batch 4A: post_process script execution on exported G-code
        # (upstream run_post_process_scripts script arm).
        src/core/services/GCodePostProcessor.cpp
        src/core/services/GCodePostProcessor.h
        # P15.11: drag-time sequential clearance preview (value-only
        # SequentialPrintClearance streams, no Print::apply).
        src/core/services/SequentialClearanceCompute.cpp
        src/core/services/SequentialClearanceCompute.h
        # B5-A (v2.5.3 texture displacement): per-volume layer stack + async
        # preview/bake pipeline + texture library over the upstream
        # build_texture_displacement engine (REUSED, not reimplemented).
        src/core/services/TextureDisplacementService.cpp
        src/core/services/TextureDisplacementService.h
        # B5-B: C++-only preview payload + revision-stamped bus (the heavy
        # preview data route; never crosses QML).
        src/core/rendering/TexturePreviewRenderData.cpp
        src/core/rendering/TexturePreviewRenderData.h
        # B5-B: the preview-surface extraction, split so PrepareSceneData.cpp
        # stays Qt-only for the standalone test targets.
        src/core/rendering/TexturePreviewExtract.cpp
        src/core/services/PresetService.cpp
        src/core/services/PresetImport.h
        src/core/services/OrcaPresetReader.h
        src/core/services/OrcaPresetReader.cpp
        src/core/services/OrcaPresetLimits.h
        src/core/services/OrcaPresetWriter.h
        src/core/services/OrcaPresetWriter.cpp
        src/core/services/FilamentIdentityIndex.cpp
        src/core/services/PresetService.h
        src/core/services/DeviceServiceMock.cpp
        src/core/services/DeviceServiceMock.h
        src/core/services/CameraService.cpp
        src/core/services/CameraService.h
        src/core/services/CloudServiceMock.cpp
        src/core/services/CloudServiceMock.h
        # feature/cloud-model-library (M2): 创想云账号面（OAuth 回调服务器 +
        # 令牌交换/持久化）与 ICloudDataPlane 真实现（账号面真、设备/同步面
        # 诚实空置——见审计文档决策记录）。
        src/core/services/OAuthCallbackServer.h
        src/core/services/OAuthCallbackServer.cpp
        src/core/services/CrealityAuthService.h
        src/core/services/CrealityAuthService.cpp
        src/core/services/CrealityCloudService.h
        src/core/services/CrealityCloudService.cpp
        # M3: 模型库 webview JS 桥（CXSWGroupInterface 协议路由）
        src/core/services/ModelLibraryBridge.h
        src/core/services/ModelLibraryBridge.cpp
        # M4: 云模型下载器（*_download_start 命令的落盘与进度）
        src/core/services/ModelDownloadService.h
        src/core/services/ModelDownloadService.cpp
        # LAN 打印机接入 L1（feature/lan-printers，协议移植自官方开源
        # CrealityPrint，AGPL-3.0）：mDNS 发现 + /info 探测
        src/core/services/MdnsDiscovery.h
        src/core/services/MdnsDiscovery.cpp
        src/core/services/LanDeviceProbe.h
        src/core/services/LanDeviceProbe.cpp
        # L2: Moonraker/4408 局域网设备服务（IDeviceDataPlane 真实现）
        src/core/services/MoonrakerDeviceService.h
        src/core/services/MoonrakerDeviceService.cpp
        # 收尾#1: 设备错误码→文案（ws err.errcode 呈现）
        src/core/services/LanErrorCodes.h
        src/core/services/LanErrorCodes.cpp
        src/core/util/RuntimeResources.cpp
        src/core/util/RuntimeResources.h
        src/core/services/ProjectService.cpp
        src/core/services/ProjectService.h
        src/core/services/project/ProjectServiceInternal.h
        src/core/services/project/ProjectServiceInternal.cpp
        src/core/services/project/ProjectConfigStore.cpp
        src/core/services/project/ProjectInstanceTransforms.cpp
        src/core/services/project/PrimitiveGeometry.h
        src/core/services/project/PrimitiveGeometry.cpp
        src/core/services/project/ProjectModelStore.cpp
        src/core/services/project/ProjectPlateSlicing.cpp
        src/core/services/project/ProjectStateFingerprint.cpp
        src/core/services/project/ProjectSnapshotStore.cpp
        src/core/services/project/ProjectIOService.cpp
        src/core/services/project/ObjColorImport.cpp
        src/core/services/project/ObjColorImport.h
        src/core/services/project/ObjColorReader.cpp
        src/core/services/project/AssemblyTransform.h
        src/core/services/project/ObjectPlacement.cpp
        src/core/services/project/GroupedImport.cpp
        src/core/services/project/BinaryStlFastReader.h
        src/core/services/project/BinaryStlFastReader.cpp
        src/core/services/project/Project3mfSidecars.cpp
        src/core/services/project/Project3mfPersistence.cpp
        src/core/services/project/ProjectGcode3mfExport.cpp
        src/core/services/project/ArchiveTarget.h
        src/core/services/project/ProjectEmbossService.cpp
        src/core/services/project/MeshEditService.cpp
        src/core/services/project/MeshRepairTransaction.cpp
        src/core/services/project/MeshRepairTransaction.h
        # 5.2 batch B6: Cut by contour -- PartSelection port as a pure
        # libslic3r-backed unit (split classification + contour map + ray pick).
        src/core/services/project/CutContourSelection.h
        src/core/services/project/CutContourSelection.cpp
        # has_valid_groove geometry gate (upstream GLGizmoCut.cpp:874-899/
        # :3448-3472 as pure libslic3r math).
        src/core/services/project/CutGrooveProfile.h
        src/core/services/project/CutGrooveProfile.cpp
        src/core/services/project/PlateArchiveMembers.h
        src/core/services/project/PlateContents.h
        src/core/services/project/PlateContents.cpp
        src/core/services/project/HistoryIdentity.h
        src/core/services/project/VolumeRemoval.h
        src/core/services/project/VolumeRemoval.cpp
        src/core/services/project/PlateLayoutService.cpp
        src/core/services/project/PlateFillBedService.cpp
        src/core/services/project/BrimEarsService.cpp
        src/core/services/project/ArrangeCompute.cpp
        src/core/services/StepMeshPrompt.cpp
        src/core/services/MultipartPrompt.cpp
        src/core/services/StepMeshPrompt.h
        src/core/services/LayerHeightEditPolicy.cpp
        src/core/services/LayerHeightEditPolicy.h
        src/core/services/OptionToggleRules.cpp
        src/core/services/OptionToggleRules.h
        src/core/services/PresetValueTransaction.cpp
        src/core/services/PresetValueTransaction.h
        src/core/services/BeltCalibration.cpp
        src/core/services/BeltCalibration.h
        src/core/services/CalibrationSliceOverlay.cpp
        src/core/services/CalibrationSliceOverlay.h
        src/core/services/PrintHostPrinterList.cpp
        src/core/services/PrintHostPrinterList.h
        # 5.2 Print Host batch A: per-host dialog capability table (the
        # upstream PrintHost virtual surface, keyed by the engine host_type
        # enum_values strings).
        src/core/services/PrintHost/PrintHostCapabilities.cpp
        src/core/services/PrintHost/PrintHostCapabilities.h
        # 5.2 Print Host batch B (D1): the real async Qt Network clients
        # (OctoPrint / Repetier / Obico) + the FIFO upload queue.
        src/core/services/PrintHost/PrintHostClient.cpp
        src/core/services/PrintHost/PrintHostClient.h
        src/core/services/PrintHost/OctoPrintHostClient.cpp
        src/core/services/PrintHost/OctoPrintHostClient.h
        src/core/services/PrintHost/RepetierHostClient.cpp
        src/core/services/PrintHost/RepetierHostClient.h
        src/core/services/PrintHost/ObicoHostClient.cpp
        src/core/services/PrintHost/ObicoHostClient.h
        # 5.2 Print Host batch C: the upstream-matched LAN/REST clients
        # (Moonraker, PrusaLink/PrusaConnect, Duet, AstroBox, CrealityPrint,
        # MKS, ESP3D, FlashAir).
        src/core/services/PrintHost/MoonrakerHostClient.cpp
        src/core/services/PrintHost/MoonrakerHostClient.h
        src/core/services/PrintHost/PrusaLinkHostClient.cpp
        src/core/services/PrintHost/PrusaLinkHostClient.h
        src/core/services/PrintHost/DuetHostClient.cpp
        src/core/services/PrintHost/DuetHostClient.h
        src/core/services/PrintHost/LanRestPrintHostClients.cpp
        src/core/services/PrintHost/LanRestPrintHostClients.h
        # 5.2 Print Host batch D: the remaining five clients (UltiMaker,
        # Flashforge, ElegooLink, SimplyPrint, 3DPrinterOS) -> 17/17 parity.
        src/core/services/PrintHost/BatchDPrintHostClients.cpp
        src/core/services/PrintHost/BatchDPrintHostClients.h
        src/core/services/PrintHost/PrintHostUploadQueue.cpp
        src/core/services/PrintHost/PrintHostUploadQueue.h
        src/core/services/CalibrationResultBatch.cpp
        src/core/services/CalibrationResultBatch.h
        src/core/services/DynamicEnumCandidates.cpp
        src/core/services/DynamicEnumCandidates.h
        # v2.5.3 B4 (混色): mixed-filament engine adapter (Slic3r::FilamentMixer
        # wrapper for the Qt UI) + the ConfigViewModel workflow slice.
        src/core/services/MixedFilamentService.cpp
        src/core/services/MixedFilamentService.h
        src/core/services/MixedSurfaceStudy.cpp
        src/core/services/MixedSurfaceStudy.h
        src/core/services/ColorRecipe.cpp
        src/core/services/ColorRecipe.h
        src/core/services/ColorRecipe_p.h
        src/core/services/ColorRecipeCatalog.cpp
        src/core/services/ColorRecipeModel.cpp
        src/core/services/ColorSpectrum.cpp
        src/core/services/ColorSpectrum.h
        src/core/services/MixedFilamentTranslations.h
        src/core/services/VariableLayerHeightService.cpp
        src/core/services/VariableLayerHeightService.h
        src/core/viewmodels/ConfigMixedFilament.cpp
        src/core/viewmodels/MixedFilamentStudy.cpp
        src/core/viewmodels/MixedFilamentEditor.cpp
        src/core/viewmodels/MixedFilamentEditor.h
        src/core/viewmodels/MixedFilamentPalette.cpp
        src/core/viewmodels/ConfigPrinterCreation.cpp
        src/core/viewmodels/ConfigPresetTransfer.cpp
        src/core/viewmodels/ConfigFilamentCreation.cpp
        src/core/viewmodels/ConfigWizardSelection.cpp
        src/core/services/PluginOverrides.cpp
        src/core/services/PluginOverrides.h
        src/core/services/UndoRedoManager.cpp
        src/core/services/UndoRedoManager.h
        src/core/services/UndoCommands.cpp
        src/core/services/project/LayerInstructionsCommand.h
        src/core/services/project/ModelImportCommand.cpp
        src/core/services/UndoCommands.h
        src/core/services/NetworkService.cpp
        src/core/services/NetworkService.h
        src/core/services/CalibrationService.cpp
        src/core/services/CalibrationService.h
        src/core/services/AppSettingsService.cpp
        src/core/services/AppSettingsService.h
        src/core/services/PluginService.cpp
        src/core/services/PluginService.h
        src/core/rendering/GizmoMath.cpp
        src/core/rendering/NavigatorCube.cpp
        src/core/rendering/NavigatorCube.h
        src/core/rendering/GizmoMath.h
        src/core/rendering/GizmoGeometry.cpp
        src/core/rendering/GizmoGeometry.h
        src/core/rendering/GizmoVertex.h
        src/core/rendering/GizmoCenter.cpp
        src/core/rendering/GizmoCenter.h
        src/core/rendering/AssemblyMeasureGeometry.cpp
        src/core/rendering/AssemblyMeasureGeometry.h
        src/core/rendering/AssembleViewDataPool.cpp
        src/core/rendering/AssembleViewDataPool.h
        src/core/rendering/ObjectPicking.cpp
        src/core/rendering/ObjectPicking.h
        # PICK-BVH: binned-SAH BVH over the scene triangle soup (Qt6
        # counterpart of the upstream per-volume MeshRaycaster AABB tree);
        # shared math lives in the header-only PickingPrimitives.h.
        src/core/rendering/PickingRaycaster.cpp
        src/core/rendering/PickingRaycaster.h
        src/core/rendering/PickingPrimitives.h
        # Phase 113 (MEASURE-02): pure-CPU ray-triangle intersection port.
        # MeshRaycaster wraps a shared_ptr<const indexed_triangle_set> (Phase
        # 112 volumeMeshIts output) over a libslic3r AABBMesh BVH; SceneRaycaster
        # caches per-volume raycasters and runs the stage-2 per-triangle pick
        # on stage-1 (ObjectPicking) candidates only (pitfall 7 fix). Both are
        # #ifdef HAS_LIBSLIC3R -- the ITS / AABBMesh types only exist there.
        src/core/rendering/MeshRaycaster.cpp
        src/core/rendering/MeshRaycaster.h
        src/core/rendering/SceneRaycaster.cpp
        src/core/rendering/SceneRaycaster.h
        # Phase 114 (MEASURE-03): Measure::Measuring instantiation per
        # volume (reuses the Phase 112 ITS source + Phase 113 raycaster hit)
        # + SurfaceFeature boundary scrubbing (pitfall 6 -- VALUES into Qt
        # POD before the libslic3r SurfaceFeature goes out of scope).
        # #ifdef HAS_LIBSLIC3R -- Measure::Measuring / SurfaceFeature only
        # exist there.
        src/core/rendering/MeasureEngine.cpp
        src/core/rendering/MeasureEngine.h
        # Phase 120 (PAINT-01): per-volume TriangleSelector owner + select_patch
        # driver. Reuses libslic3r's TriangleSelector byte-for-byte (NOT a
        # reimplementation) -- the engine wraps ctor/select_patch/get_facets/
        # serialize/deserialize with a per-volume cache fed by
        # ProjectService::volumeMeshTriangleMesh (the aliasing shared_ptr
        # that keeps the TriangleMesh alive for the selector's reference).
        # #ifdef HAS_LIBSLIC3R -- TriangleSelector / TriangleMesh only exist
        # there. Pure C++ (no Qt widget dependency) so unit-testable.
        src/core/rendering/PaintSection.cpp
        src/core/rendering/PaintSection.h
        src/core/rendering/PaintEngine.cpp
        src/core/rendering/PaintEngine.h
        src/core/rendering/PaintOverlayBuilder.h
        src/core/model/PartPlate.cpp
        src/core/model/PartPlate.h
        src/core/model/PartPlateList.cpp
        src/core/model/PartPlateList.h
        # X6 (2026-10-15): object-list panel scene-tree bridge. QAbstractItemModel
        # mirror of upstream ObjectDataViewModel (plates -> objects ->
        # volumes/instances); reads ProjectService source indices + the VM
        # clusters, mutates only through EditorViewModel's undo-wired methods.
        src/core/model/SceneTreeModel.cpp
        src/core/model/SceneTreeModel.h
        src/core/viewmodels/EditorViewModel.cpp
        src/core/viewmodels/EditorViewModel.h
        src/core/viewmodels/editor/EditorViewModelInternal.h
        src/core/viewmodels/editor/EditorDomainViewModels.h
        src/core/viewmodels/editor/EditorDomainViewModels.cpp
        src/core/viewmodels/editor/EditorTransformGizmo.cpp
        src/core/viewmodels/editor/EditorTransformTargets.h
        src/core/viewmodels/editor/EditorTransformPanelValues.cpp
        src/core/viewmodels/editor/EditorMeshTools.cpp
        src/core/viewmodels/editor/EditorMeshRepair.cpp
        # 5.2 batches B4/B5: connector per-pin select/delete/bulk edit +
        # non-manifold prompt / real ModelVolume::repair flow (PHASE-E-SIZE
        # slice out of EditorMeshTools/EditorTransformGizmo).
        src/core/viewmodels/editor/EditorCutConnectorActions.cpp
        # 5.2 batch B6: contour selection state + gates + overlay feed
        # (PHASE-E-SIZE slice, mirrors the B4/B5 connector TU split).
        src/core/viewmodels/editor/EditorCutContourActions.cpp
        src/core/viewmodels/editor/EditorBrimEars.cpp
        src/core/viewmodels/editor/EditorVariableLayerHeight.cpp
        src/core/viewmodels/editor/EditorPaintAndMeasure.cpp
        src/core/viewmodels/editor/EditorSceneSelection.cpp
        src/core/viewmodels/editor/EditorInstanceSelection.cpp
        src/core/viewmodels/editor/EditorObjectActions.cpp
        src/core/viewmodels/editor/EditorObjColor.cpp
        src/core/viewmodels/editor/EditorMixedFilament.cpp
        src/core/viewmodels/editor/EditorAssembleActions.cpp
        src/core/viewmodels/editor/EditorCloneActions.cpp
        src/core/viewmodels/editor/EditorPlateCoordinator.cpp
        src/core/viewmodels/editor/AutoSliceController.cpp
        src/core/viewmodels/editor/EditorMultiNozzleSurface.cpp
        src/core/viewmodels/editor/EditorBedCollisionVolumes.cpp
        # B5-A: the EditorViewModel texture-displacement surface (PHASE-E-SIZE
        # split; service wiring + metadata-only QML boundary).
        src/core/viewmodels/editor/EditorTextureDisplacement.cpp
        src/core/viewmodels/editor/EditorAlignCommands.cpp
        src/core/viewmodels/editor/EditorWorkspaceActions.cpp
        src/core/viewmodels/PreviewViewModel.cpp
        src/core/viewmodels/PreviewViewModel.h
        src/core/viewmodels/MonitorViewModel.cpp
        src/core/viewmodels/MonitorViewModel.h
        src/core/viewmodels/ConfigViewModel.cpp
        src/core/viewmodels/ConfigViewModel.h
        src/core/viewmodels/HomeViewModel.cpp
        src/core/viewmodels/HomeViewModel.h
        src/core/viewmodels/SettingsViewModel.cpp
        src/core/viewmodels/SettingsViewModel.h
        src/core/viewmodels/ProjectViewModel.cpp
        src/core/viewmodels/ProjectViewModel.h
        src/core/viewmodels/CalibrationViewModel.cpp
        src/core/viewmodels/CalibrationViewModel.h
        src/core/viewmodels/MultiMachineViewModel.cpp
        src/core/viewmodels/MultiMachineViewModel.h
        src/core/viewmodels/AmsMaterialsViewModel.cpp
        src/core/viewmodels/AmsMaterialsViewModel.h
        src/core/model/ConfigOptionModel.cpp
        src/core/model/ConfigOptionModel.h
        src/core/model/ConfigOptionFilterProxy.cpp
        src/core/model/ConfigOptionFilterProxy.h
        src/core/model/OptionLabelTable.cpp
        src/core/model/OptionLabelTable.h
        src/core/model/PresetListModel.cpp
        src/core/model/PresetListModel.h
        src/qml_gui/Renderer/CameraController.cpp
        src/qml_gui/Renderer/CameraController.h
        src/qml_gui/Renderer/IRenderPass.h
        src/qml_gui/Renderer/RhiBackendSelector.cpp
        src/qml_gui/Renderer/RhiBackendSelector.h
        src/qml_gui/Renderer/RhiDeviceContext.cpp
        src/qml_gui/Renderer/RhiDeviceContext.h
        src/qml_gui/Renderer/RhiViewport.cpp
        src/qml_gui/Renderer/RhiViewport.h
        src/qml_gui/Renderer/ViewportPlateIcons.cpp
        # 5.2 batch B4: connector-pin pick + rect selection (PHASE-E-SIZE
        # slice of ViewportInputController.cpp).
        src/qml_gui/Renderer/ViewportCutConnectorPick.cpp
        src/qml_gui/Renderer/ViewportInputController.cpp
        src/qml_gui/Renderer/ViewportGizmoInput.cpp
        src/qml_gui/Renderer/RhiViewportRenderer.cpp
        src/qml_gui/Renderer/RhiViewportRenderer.h
        src/qml_gui/Renderer/RhiViewportSync.cpp
        src/qml_gui/Renderer/passes/RenderPasses.h
        src/qml_gui/Renderer/passes/BedGridPass.cpp
        src/qml_gui/Renderer/passes/ModelMeshPass.cpp
        # B5-B: the texture-displacement preview-surface pass (shaded +
        # uvcheck pipelines over the C++-bus preview payload).
        src/qml_gui/Renderer/passes/TextureDisplacementPass.cpp
        src/qml_gui/Renderer/passes/InstancedModelPass.cpp
        src/qml_gui/Renderer/passes/GCodeToolpathPass.cpp
        src/qml_gui/Renderer/passes/GCodeToolpathPass.h
        src/qml_gui/Renderer/passes/GizmoPass.cpp
        src/qml_gui/Renderer/passes/OverlayPass.cpp
        src/core/rendering/PrepareSceneData.cpp
        src/core/rendering/PrepareSceneData.h
        src/core/rendering/MeshBufferPool.cpp
        src/core/rendering/MeshBufferPool.h
        # Batch 4B: crease-aware smooth vertex normals (MeshChunk::create).
        src/core/rendering/SmoothNormals.cpp
        src/core/rendering/SmoothNormals.h
        # Batch 4B: multi-plate bed texture/model layout helpers.
        src/core/rendering/BedSurfaceLayout.cpp
        src/core/rendering/BedSurfaceLayout.h
        src/core/rendering/MeshLodBuilder.cpp
        src/core/rendering/MeshLodBuilder.h
        src/core/services/PreviewExtruderColor.cpp
        src/core/rendering/SceneRenderStore.cpp
        src/core/rendering/SceneRenderStore.h
        src/core/rendering/PreviewToolpathGeometry.cpp
        src/core/rendering/PreviewToolpathGeometry.h
        src/core/rendering/ViewportContextHit.h
        src/core/theme/ThemeTokens.h
    )
    if(APPLE)
        target_sources(owzx_app_core PRIVATE src/qml_gui/Renderer/MetalGeometry.mm)
        set_source_files_properties(src/qml_gui/Renderer/MetalGeometry.mm PROPERTIES
            COMPILE_OPTIONS "-fobjc-arc" SKIP_PRECOMPILE_HEADERS ON)
        set_target_properties(owzx_app_core PROPERTIES OBJCXX_STANDARD 17 OBJCXX_STANDARD_REQUIRED ON)
        target_link_libraries(owzx_app_core PUBLIC "-framework Metal" "-framework Foundation")
    endif()
    qt_add_resources(owzx_app_core "slice_recommendations"
        PREFIX "/" BASE "${CMAKE_CURRENT_SOURCE_DIR}/resources"
        FILES resources/ai/slice_recommendations.json resources/ai/pixal-mv-transforms.json)

    qt_add_resources(owzx_app_core "vehicle_fit"
        PREFIX "/vehicle" BASE "${CMAKE_CURRENT_SOURCE_DIR}/scripts/cad/vehicle_fit"
        FILES scripts/cad/vehicle_fit/contours.py scripts/cad/vehicle_fit/fitting.py
              scripts/cad/vehicle_fit/measurements.py scripts/cad/vehicle_fit/surface.py
              scripts/cad/vehicle_fit/details.py scripts/cad/vehicle_fit/reconstruction.py
              scripts/cad/vehicle_fit/landmarks.py scripts/cad/vehicle_fit/panel_parts.py
              scripts/cad/vehicle_fit/review.py scripts/cad/vehicle_fit/controls.json
              scripts/cad/vehicle_fit/sculpt.py scripts/cad/vehicle_fit/sculpt.json
              scripts/cad/vehicle_fit/zeekr_001.py scripts/cad/vehicle_fit/run.py)

    if(WIN32 AND EXISTS "${CMAKE_SOURCE_DIR}/src/core/debug/CrashHandlerWin.cpp")
        target_sources(owzx_app_core PRIVATE
            src/core/debug/CrashHandlerWin.cpp
            src/core/debug/CrashHandlerWin.h
            src/core/debug/EarlyCrashDiag.cpp
        )
    endif()

    if(NOT WIN32 AND EXISTS "${CMAKE_SOURCE_DIR}/src/core/debug/CrashHandlerMac.cpp")
        target_sources(owzx_app_core PRIVATE
            src/core/debug/CrashHandlerMac.h
            src/core/debug/CrashHandlerMac.cpp
        )
    endif()

    target_sources(owzx_app_core PRIVATE
        src/core/util/SingleInstanceGuard.h
        src/core/util/SingleInstanceGuard.cpp
    )
    target_sources(owzx_app_core PRIVATE
        src/core/services/AutoSaveService.h
        src/core/services/AutoSaveService.cpp
    )

    # v2.5 DEV-01: MQTT 客户端（paho-mqtt C 异步接口）
    target_sources(owzx_app_core PRIVATE
        src/core/services/MqttClient.h
        src/core/services/MqttClient.cpp
    )
    # v2.6 SSDP-01: SSDP 设备发现
    target_sources(owzx_app_core PRIVATE
        src/core/services/SsdpDiscovery.h
        src/core/services/SsdpDiscovery.cpp
    )
    # Bambu LAN-Only 开放协议客户端（Worker AL）：SSDP 发现 + MQTTS 8883
    # 遥测/控制 + FTPS 990 上传，复用 SsdpDiscovery/MqttClient/FtpUploader。
    # 零闭源 bambu_networking、零云登录（LAN-Only 开发者模式）。
    target_sources(owzx_app_core PRIVATE
        src/core/services/BambuLanClient.h
        src/core/services/BambuLanClient.cpp
    )
    # v2.6 CAM-01: 摄像头视频流（FFmpeg RTSP 解码）
    target_sources(owzx_app_core PRIVATE
        src/core/services/CameraStream.h
        src/core/services/CameraStream.cpp
    )
    # v2.6 CAM-03: 摄像头图像提供者（QQuickImageProvider → QML Image）
    target_sources(owzx_app_core PRIVATE
        src/qml_gui/CameraImageProvider.h
        src/qml_gui/CameraImageProvider.cpp
        # B5-B: texture-displacement layer thumbnails (image://texturethumb).
        src/qml_gui/TextureThumbnailProvider.h
        src/qml_gui/TextureThumbnailProvider.cpp
    )
    # v2.8 P2-C: FTP 上传服务（libcurl FTPS，发送打印任务到 Bambu 打印机）
    target_sources(owzx_app_core PRIVATE
        src/core/services/FtpUploader.h
        src/core/services/FtpUploader.cpp
    )
    # 创想云接入基座（feature/cloud-model-library M1，协议移植自官方开源
    # CrealityPrint，AGPL-3.0；决策记录见 docs/依赖与协议边界审计.md）：
    # CrealityCloudConfig = 端点/请求头/OAuth clientId/UA/DUID 唯一配置层；
    # CloudHttpClient = QNetworkAccessManager 异步薄封装（归一化响应）。
    target_sources(owzx_app_core PRIVATE
        src/core/services/CrealityCloudConfig.h
        src/core/services/CrealityCloudConfig.cpp
        src/core/services/CloudHttpClient.h
        src/core/services/CloudHttpClient.cpp
    )
    # Startup and manual release checks share one service. The backend adapter
    # handles presentation while the generated build version drives comparison.
    # Upstream: GUI_App.cpp, check_new_version_sf.
    target_sources(owzx_app_core PRIVATE
        src/core/services/UpdateCheckService.h
        src/core/services/UpdateCheckService.cpp
    )
    if(EXISTS "${CMAKE_BINARY_DIR}/libslic3r_generated/libslic3r_version.h")
        target_include_directories(owzx_app_core PRIVATE
            "${CMAKE_BINARY_DIR}/libslic3r_generated")
    endif()
    # AI assistant (OWzx-only, docs/ai-control.md):
    # AppToolRegistry exposes app actions as JSON-Schema tools;
    # NativeAiAgentRuntime runs the HTTP/2 SSE LLM + tool-calling loop in-process;
    # AiCliAdapter adds local official CLI backends (codex / claude / agy,
    # documented non-interactive streaming JSON subprocesses, no API key);
    # McpHttpServer serves optional external MCP clients on 127.0.0.1;
    # AiViewModel drives the pure native QtQuick ChatSidebar.
    target_sources(owzx_app_core PRIVATE
        src/core/services/CadParametricService.h
        src/core/services/CadParametricService.cpp
        src/core/services/CadArchiveBindings.h
        src/core/viewmodels/editor/CadTimelinePreview.h
        src/core/viewmodels/editor/CadTimelinePreview.cpp
        # CAD sandbox subprocess layer + .3mf parametric-CAD persistence
        # (extracted from CadParametricService.cpp; service stays the sole
        # public entry point, header unchanged).
        src/core/services/CadSandboxRunner.h
        src/core/services/CadSandboxRunner.cpp
        src/core/services/CadProjectPersistence.h
        src/core/services/CadProjectPersistence.cpp
        src/core/viewmodels/Vibe3DViewModel.h
        src/core/viewmodels/Vibe3DViewModel.cpp
        src/core/services/VibePartEdit.h
        src/core/services/VibePartEdit.cpp
        src/core/services/VibeContact.cpp
        src/core/services/VibeSurface.cpp
        src/core/services/VibeCodex.cpp
        src/core/services/VibeVision.cpp
        src/core/services/VibeVision.h
        src/core/services/VibeSegmentation.cpp
        src/core/services/VibeMeshRepair.cpp
        src/core/services/VibeMeshRepair.h
        src/core/services/VibeSemantic.cpp
        src/core/services/VibePose.cpp
        src/core/services/VibePoseBend.cpp
        src/core/services/VibePoseBend.h
        src/core/services/VibeQuality.cpp
        src/core/services/VibeQualityContacts.h
        src/core/services/VibeQuality.h
        src/core/services/VibePose.h
        src/core/services/VibeSemanticGeometry.h
        src/core/viewmodels/Vibe3DGuidance.cpp
        src/core/viewmodels/Vibe3DReview.cpp
        src/core/services/VibeSegmentation.h
        src/core/services/VibeReconstruction.cpp
        src/core/services/VibeReconstruction.h
        src/core/viewmodels/Vibe3DCreation.cpp
        src/core/services/VibeSculpt.cpp
        src/core/services/CadQuadViewRenderer.h
        src/core/services/CadQuadViewRenderer.cpp
        src/core/ai/AppToolRegistry.h
        src/core/ai/AppToolRegistry.cpp
        src/core/ai/AiToolHelpers.h
        src/core/ai/AiToolPolicy.h
        src/core/ai/AiSceneTools.cpp
        src/core/ai/AiPresetSliceTools.cpp
        src/core/ai/AiCadTools.cpp
        src/core/ai/AiCliAdapter.h
        src/core/ai/AiCliAdapter.cpp
        src/core/ai/McpHttpServer.h
        src/core/ai/McpHttpServer.cpp
        src/core/ai/OllamaAdapter.h
        src/core/ai/OllamaAdapter.cpp
        src/core/viewmodels/LocalAiViewModel.h
        src/core/viewmodels/LocalAiViewModel.cpp
        src/core/ai/LocalAiStore.h
        src/core/ai/LocalAiStore.cpp
        src/core/ai/NativeAiAgentRuntime.h
        src/core/ai/NativeAiAgentRuntime.cpp
        src/core/ai/AiSseParsers.h
        src/core/ai/AiSseParsers.cpp
        src/core/ai/PhotoDiagnosisService.h
        src/core/ai/PhotoDiagnosisService.cpp
        src/core/ai/AiSystemPrompt.h
        src/core/ai/AiSystemPrompt.cpp
        src/core/viewmodels/AiViewModel.h
        src/core/viewmodels/AiViewModel.cpp
        src/core/viewmodels/AiReferenceImages.cpp
        src/core/services/MultiViewPackage.h
        src/core/services/MultiViewPackage.cpp
        src/core/rendering/VehiclePreview.h
        src/core/rendering/VehiclePreview.cpp
        src/core/services/VehicleSolid.cpp
        src/core/services/VehicleSolid.h
        src/core/services/VehicleFit.h
        src/core/services/VehicleFit.cpp
        src/core/services/VehicleReview.h
        src/core/services/VehicleReview.cpp
        src/core/viewmodels/MultiViewViewModel.h
        src/core/viewmodels/MultiViewViewModel.cpp
        src/core/viewmodels/SliceDoctorViewModel.h
        src/core/viewmodels/SliceDoctorViewModel.cpp
        # 切片医生 (pre-slice health check + post-slice G-code audit +
        # product wiring + the doctor config transaction; see
        # docs/ai-control.md).
        src/core/services/doctor/SlicePreflight.h
        src/core/services/doctor/SlicePreflight.cpp
        src/core/services/doctor/GCodeProcessAudit.h
        src/core/services/doctor/GCodeProcessAudit.cpp
        src/core/services/doctor/DoctorConfigTransaction.h
        src/core/services/doctor/DoctorConfigTransaction.cpp
        src/core/services/doctor/SliceDoctorController.h
        src/core/services/doctor/SliceDoctorController.cpp
    )
    if(NOT WIN32)
        set_source_files_properties(src/core/services/VibeReconstruction.cpp PROPERTIES COMPILE_DEFINITIONS "OWZX_VIBE_RUNNER=\"${CMAKE_CURRENT_SOURCE_DIR}/scripts/cad/vibe_reconstruct.py\"")
    endif()
    # resolveRelativeCadAsset() (OWZX_CAD_SOURCE_DIR fallback) lives in
    # CadSandboxRunner.cpp, so the source-tree override applies there too.
    set_source_files_properties(src/core/services/CadParametricService.cpp
                                src/core/services/CadSandboxRunner.cpp PROPERTIES
        COMPILE_DEFINITIONS "OWZX_CAD_SOURCE_DIR=\"${CMAKE_SOURCE_DIR}\""
    )
    if(APPLE)
        # macOS ships libcurl as an SDK tbd (linked via -lcurl); the static
        # libcurl.lib convention below is Windows/deps-specific. curl.h comes
        # from the SDK's default header path.
        target_link_libraries(owzx_app_core PUBLIC curl)
    else()
        # 链接 libcurl 静态库（DEPS_PREFIX/lib/libcurl.lib）
        # CURL_STATICLIB 必须定义，否则 curl.h 用 __declspec(dllimport) 声明符号
        # （静态库不提供 __imp_ 存根 → 链接错误 __imp_curl_easy_*）
        find_library(CURL_LIB NAMES libcurl curl
                     PATHS "${DEPS_PREFIX}/lib" NO_DEFAULT_PATH)
        if(CURL_LIB)
            target_compile_definitions(owzx_app_core PUBLIC CURL_STATICLIB)
            target_link_libraries(owzx_app_core PUBLIC ${CURL_LIB})
            target_include_directories(owzx_app_core PUBLIC "${DEPS_PREFIX}/include")
        else()
            message(WARNING "libcurl not found in DEPS_PREFIX, FTP upload disabled")
        endif()
    endif()
    # O3: vendored meshoptimizer (MIT, vendor/meshoptimizer/LICENSE.md)
    # -- per-batch vertex-cache index reordering in the v3 parse
    # (PrepareSceneData::parseIndexedMeshV3). Minimal set: allocator +
    # vcacheoptimizer + vfetchoptimizer.
    add_library(owzx_meshopt STATIC
        vendor/meshoptimizer/allocator.cpp
        vendor/meshoptimizer/vcacheoptimizer.cpp
        vendor/meshoptimizer/vfetchoptimizer.cpp
    )
    # The tree's Ninja generator emits module-scan rule variants; a bare new
    # target references the _unscanned rule that was never generated
    # (mixed-generation state). These translation units are plain C++.
    set_target_properties(owzx_meshopt PROPERTIES CXX_SCAN_FOR_MODULES OFF)
    target_include_directories(owzx_app_core PUBLIC
        "${CMAKE_SOURCE_DIR}/vendor/meshoptimizer")
    target_link_libraries(owzx_app_core PUBLIC owzx_meshopt)
    # FFmpeg is optional in this migration build. Compile the RTSP decoder only
    # when headers and all required libraries are present.
    set(OWZX_FFMPEG_COMPONENTS avcodec avformat avutil swscale)
    find_path(FFMPEG_INCLUDE_DIR NAMES libavformat/avformat.h
              PATHS "${DEPS_PREFIX}/include" "${VCPKG_INSTALLED_DIR}/include"
              NO_DEFAULT_PATH)
    if(APPLE AND NOT FFMPEG_INCLUDE_DIR)
      # macOS (Homebrew): ffmpeg lives in the default prefix, outside the
      # deps/VCPKG roots above — retry the standard search paths before
      # declaring it absent (CameraStream/RTSP was otherwise a guaranteed
      # degradation on every Homebrew build).
      find_path(FFMPEG_INCLUDE_DIR NAMES libavformat/avformat.h)
    endif()
    set(OWZX_FFMPEG_LIBS "")
    set(OWZX_FFMPEG_AVAILABLE TRUE)
    foreach(ffmpeg_lib IN LISTS OWZX_FFMPEG_COMPONENTS)
        find_library(FFMPEG_${ffmpeg_lib}_LIB NAMES ${ffmpeg_lib}
                     PATHS "${DEPS_PREFIX}/lib" "${VCPKG_INSTALLED_DIR}/lib"
                     NO_DEFAULT_PATH)
        if(APPLE AND NOT FFMPEG_${ffmpeg_lib}_LIB)
          find_library(FFMPEG_${ffmpeg_lib}_LIB NAMES ${ffmpeg_lib})
        endif()
        if(FFMPEG_${ffmpeg_lib}_LIB)
            list(APPEND OWZX_FFMPEG_LIBS ${FFMPEG_${ffmpeg_lib}_LIB})
        else()
            set(OWZX_FFMPEG_AVAILABLE FALSE)
            message(WARNING "FFmpeg ${ffmpeg_lib} not found")
        endif()
    endforeach()
    if(FFMPEG_INCLUDE_DIR AND OWZX_FFMPEG_AVAILABLE)
        target_compile_definitions(owzx_app_core PUBLIC OWZX_HAS_FFMPEG=1)
        target_include_directories(owzx_app_core PUBLIC "${FFMPEG_INCLUDE_DIR}")
        target_link_libraries(owzx_app_core PUBLIC ${OWZX_FFMPEG_LIBS})
    else()
        message(WARNING "FFmpeg headers/libs not found; RTSP camera stream decoding disabled")
    endif()
    # 链接 paho-mqtt 静态库（DEPS_PREFIX/lib/paho-mqtt3a-static.lib）
    find_library(PAHO_MQTT_LIB NAMES paho-mqtt3a-static paho-mqtt3as-static
                 PATHS "${DEPS_PREFIX}/lib" "${PAHO_MQTT_PREFIX}/lib" "${VCPKG_STATIC_MD_INSTALLED_DIR}/lib" "${VCPKG_INSTALLED_DIR}/lib"
                 NO_DEFAULT_PATH)
    if(NOT PAHO_MQTT_LIB AND UNIX)
        # Linux / macOS (Homebrew): libpaho-mqtt ships libpaho-mqtt3as
        # (async + TLS; MqttClient.cpp uses MQTTAsync_SSLOptions) without the
        # Windows "-static" suffix.
        find_library(PAHO_MQTT_LIB NAMES paho-mqtt3as paho-mqtt3a
                     PATHS "${DEPS_PREFIX}/lib")
    endif()
    if(PAHO_MQTT_LIB)
        target_link_libraries(owzx_app_core PUBLIC ${PAHO_MQTT_LIB})
        if(EXISTS "${PAHO_MQTT_PREFIX}/include/MQTTAsync.h")
            target_include_directories(owzx_app_core PUBLIC "${PAHO_MQTT_PREFIX}/include")
        elseif(EXISTS "${VCPKG_STATIC_MD_INSTALLED_DIR}/include/MQTTAsync.h")
            target_include_directories(owzx_app_core PUBLIC "${VCPKG_STATIC_MD_INSTALLED_DIR}/include")
        elseif(EXISTS "${VCPKG_INSTALLED_DIR}/include/MQTTAsync.h")
            target_include_directories(owzx_app_core PUBLIC "${VCPKG_INSTALLED_DIR}/include")
        endif()
    else()
        message(WARNING "paho-mqtt not found in DEPS_PREFIX, MQTT features disabled")
    endif()

    target_include_directories(owzx_app_core PUBLIC
        src
        ${OWZX_UPSTREAM_ROOT}/src
    )
    if(BUILD_LIBSLIC3R AND TARGET libslic3r)
        target_compile_definitions(owzx_app_core PUBLIC HAS_LIBSLIC3R=1)
        if(WIN32 AND TARGET CGAL::CGAL)
            # curl and FFmpeg can put an old all-in-one dependency prefix
            # before the transitive engine includes. The GUI and its consumers
            # must compile CGAL templates against the same headers as libslic3r.
            target_include_directories(owzx_app_core SYSTEM BEFORE PUBLIC
                "$<TARGET_PROPERTY:CGAL::CGAL,INTERFACE_INCLUDE_DIRECTORIES>")
        endif()
        if(MSVC)
            target_compile_definitions(owzx_app_core PRIVATE
                BOOST_ALL_NO_LIB
                BOOST_USE_WINAPI_VERSION=0x602
                BOOST_SYSTEM_USE_UTF8
            )
        endif()
    endif()
    # Qt AUTOMOC needs compile definitions and include paths from Qt modules.
    # libslic3r PUBLIC linkage propagates generated-header dirs (libslic3r_version.h).
    # Qt6::WebChannel is linked only when optional WebEngine panels are enabled;
    # Qt6WebEngineQuick itself stays dynamically loaded at runtime.
    target_link_libraries(owzx_app_core PUBLIC
        Qt6::Qml Qt6::Quick Qt6::QuickControls2 Qt6::OpenGL Qt6::Concurrent Qt6::Network Qt6::GuiPrivate Qt6::Svg Qt6::WebSockets
    )
    if(OWZX_WEBENGINE_FOUND)
        target_compile_definitions(owzx_app_core PUBLIC OWZX_WEBENGINE_ENABLED=1)
        target_link_libraries(owzx_app_core PUBLIC Qt6::WebChannel)
    else()
        target_compile_definitions(owzx_app_core PUBLIC OWZX_WEBENGINE_ENABLED=0)
    endif()
    if(BUILD_LIBSLIC3R AND TARGET libslic3r)
        target_link_libraries(owzx_app_core PUBLIC libslic3r)
    endif()
    if(UNIX AND NOT APPLE)
        # OCCT's TKService (Font_FontMgr) and Qt's xcb plugin both reference
        # fontconfig; as a shared DSO it must appear on every link line that
        # pulls those static archives. Qt6Gui's freetype is the same story.
        find_package(Freetype QUIET)
        if(TARGET Freetype::Freetype)
            target_link_libraries(owzx_app_core PUBLIC fontconfig Freetype::Freetype)
        else()
            target_link_libraries(owzx_app_core PUBLIC fontconfig freetype)
        endif()
    endif()

    # ── QML 模块（S8, 2026-10-14）────────────────────────────────────────
    # The bare .qrc manifests are replaced by a real qt_add_qml_module module
    # tree (URI OWzx, qmlcachegen bytecode, auto qmldir/qmltypes, qmllint
    # tooling targets). The module is defined in src/qml_gui/CMakeLists.txt
    # so its QML_FILES are listed relative to the module root; see the
    # block comment there for the full rationale (shared owzx_qml STATIC
    # target: OWzxSlicer exe + QmlSmokeTests embed the identical tree).
    # Supply moc metadata for QML_FOREIGN declarations without a QtQml dependency in core.
    qt6_extract_metatypes(owzx_app_core)
    add_subdirectory(src/qml_gui)

    # ── 主程序 ────────────────────────────────────────────────────────────
    # Non-QML resource trees (assets/fonts/icons, web chat, the
    # /qtquickcontrols2.conf style pin) stay plain AUTORCC manifests here —
    # see the note in src/qml_gui/CMakeLists.txt for why they cannot live on
    # the owzx_qml static library.
    qt_add_executable(OWzxSlicer
        src/qml_gui/main_qml.cpp
        src/qml_gui/qml_assets.qrc
        src/qml_gui/qml_web.qrc
    )
    target_link_libraries(OWzxSlicer PRIVATE owzx_app_core owzx_qml)
    # EmberSlice (macOS packaging): real .app bundle with the EmberSlice icon
    # so the binary is double-clickable / Dock-visible / Finder-launchable
    # instead of a bare executable. Windows/Linux keep the bare target. The
    # bundle *directory* still follows the OWzxSlicer target name (no
    # OUTPUT_NAME override), while CFBundleName/CFBundleDisplayName carry the
    # EmberSlice brand; the GUI identifier stays com.owzx.OWzxSlicer so
    # existing user settings keep working.
    if(APPLE)
        set(OWZX_APP_ICON "${CMAKE_SOURCE_DIR}/resources/branding/EmberSlice.icns")
        if(NOT OWZX_VERSION MATCHES "^([0-9]+[.][0-9]+[.][0-9]+)")
            message(FATAL_ERROR "OWZX_VERSION must start with a numeric macOS bundle version")
        endif()
        set(owzx_bundle_version "${CMAKE_MATCH_1}")
        set_target_properties(OWzxSlicer PROPERTIES
            MACOSX_BUNDLE TRUE
            MACOSX_BUNDLE_BUNDLE_NAME "EmberSlice"
            MACOSX_BUNDLE_GUI_IDENTIFIER "com.owzx.OWzxSlicer"
            MACOSX_BUNDLE_BUNDLE_VERSION "${owzx_bundle_version}"
            MACOSX_BUNDLE_ICON_FILE "EmberSlice.icns"
            MACOSX_BUNDLE_INFO_PLIST "${CMAKE_SOURCE_DIR}/resources/branding/Info.plist.in"
        )
        set(owzx_cad_assets scripts/cad/vibe_reconstruct.py scripts/cad/setup_vibe_reconstruction.py
            scripts/cad/triposr-requirements.txt scripts/cad/run_build123d_sandbox.py scripts/cad/run_threejs_sandbox.mjs)
        target_sources(OWzxSlicer PRIVATE "${OWZX_APP_ICON}" ${owzx_cad_assets})
        set_source_files_properties(${owzx_cad_assets} PROPERTIES
            MACOSX_PACKAGE_LOCATION "Resources/scripts/cad")
        set_source_files_properties("${OWZX_APP_ICON}" PROPERTIES
            MACOSX_PACKAGE_LOCATION "Resources")
    endif()
    # includes it transitively, so main_qml.cpp pulls it in under this define.
    if(OWZX_QML_HOT_RELOAD)
        target_compile_definitions(OWzxSlicer PRIVATE QT_QML_DEBUG)
    endif()
    target_link_libraries(OWzxSlicer PRIVATE
        Qt6::Qml Qt6::Quick Qt6::QuickControls2 Qt6::OpenGL Qt6::Concurrent Qt6::Svg
    )
    if(UNIX AND NOT APPLE)
        # Qt's xcb platform plugin drags fontconfig in as a DSO; the static
        # qrc TU pulling Qt Gui symbols makes ld require it explicitly. The
        # direct OCCT static archives in this link line also reference it
        # (TKService Font_FontMgr) — PUBLIC propagation does not cross the
        # INTERFACE libslic3r boundary, so link both here as well.
        target_link_libraries(OWzxSlicer PRIVATE fontconfig freetype)
    endif()
    # NOTE: Qt6::WebEngineQuick/Qt6::WebChannel are intentionally NOT linked
    # into the exe. The WebEngine DLLs load dynamically via the QtWebEngine
    # QML plugin (and QLibrary in main); statically importing them made the
    # loader abort pre-main on machines where old dependency DLLs sit next to
    # the exe (entry-point error against Qt6WebEngineCore). Dynamic loading
    # keeps startup decoupled from the web stack.
    # Use the same compiled shaders in the app and the native window tests.
    # An object library keeps the resource initializers in both executables.
    add_library(owzx_viewport_shaders OBJECT)
    target_sources(owzx_viewport_shaders PRIVATE src/qml_gui/Renderer/shaders/gcode_common.vert)
    target_link_libraries(owzx_viewport_shaders PRIVATE Qt6::Core)
    target_link_libraries(OWzxSlicer PRIVATE owzx_viewport_shaders)
    qt_add_shaders(owzx_viewport_shaders "rhi_viewport_shaders"
        PREFIX
            "/rhi_viewport/shaders"
        BASE
            "src/qml_gui/Renderer/shaders"
        FILES
            src/qml_gui/Renderer/shaders/rhi_viewport.vert
            src/qml_gui/Renderer/shaders/rhi_viewport.frag
            src/qml_gui/Renderer/shaders/rhi_gizmo.vert
            src/qml_gui/Renderer/shaders/rhi_gizmo.frag
            src/qml_gui/Renderer/shaders/bed_texture.vert
            src/qml_gui/Renderer/shaders/model_lit.vert
            src/qml_gui/Renderer/shaders/model_lit.frag
            src/qml_gui/Renderer/shaders/nozzle_marker.vert
            src/qml_gui/Renderer/shaders/model_p3.vert
            src/qml_gui/Renderer/shaders/paint_instanced.vert
            src/qml_gui/Renderer/shaders/model_p3.frag
            src/qml_gui/Renderer/shaders/model_p3i.vert
            src/qml_gui/Renderer/shaders/model_p3i.frag
            src/qml_gui/Renderer/shaders/model_tint.vert
            src/qml_gui/Renderer/shaders/model_tint.frag
            src/qml_gui/Renderer/shaders/model_p3f.frag
            src/qml_gui/Renderer/shaders/bold_line.vert
            src/qml_gui/Renderer/shaders/bold_line.frag
            src/qml_gui/Renderer/shaders/bg_gradient.vert
            src/qml_gui/Renderer/shaders/bg_gradient.frag
            src/qml_gui/Renderer/shaders/shadow_caster.vert
            src/qml_gui/Renderer/shaders/shadow_caster.frag
            src/qml_gui/Renderer/shaders/ground_shadow.vert
            src/qml_gui/Renderer/shaders/ground_shadow.frag
    )
    # BEDTEX-AF: the anisotropic bed-texture sampler needs GLSL 130+ features
    # (textureLod/textureSize/dFdx), so it ships without the legacy 100es/120
    # GLSL variants. On GLES2-only contexts the channel degrades gracefully
    # (loadShader -> invalid -> the plate keeps fill+grid without the photo).
    qt_add_shaders(owzx_viewport_shaders "rhi_viewport_shaders_modern"
        PREFIX
            "/rhi_viewport/shaders"
        BASE
            "src/qml_gui/Renderer/shaders"
        GLSL
            150
        FILES
            src/qml_gui/Renderer/shaders/bed_texture.frag
            # B5-B: texture-displacement preview needs derivatives
            # (dFdx/dFdy) + explicit-LOD sampling, so it ships with the
            # modern GLSL 150+ floor like bed_texture/gcode_instanced.
            src/qml_gui/Renderer/shaders/texture_displacement_shaded.vert
            src/qml_gui/Renderer/shaders/texture_displacement_shaded.frag
            src/qml_gui/Renderer/shaders/texture_displacement_uvcheck.vert
            src/qml_gui/Renderer/shaders/texture_displacement_uvcheck.frag
            src/qml_gui/Renderer/shaders/gcode_instanced.vert
            src/qml_gui/Renderer/shaders/gcode_instanced.frag
            src/qml_gui/Renderer/shaders/gcode_lines.vert
            src/qml_gui/Renderer/shaders/gcode_lines.frag
            src/qml_gui/Renderer/shaders/gcode_markers.vert
            src/qml_gui/Renderer/shaders/gcode_markers.frag
            src/qml_gui/Renderer/shaders/model_tint_lit.frag
            src/qml_gui/Renderer/shaders/model_instanced.vert
            src/qml_gui/Renderer/shaders/model_instanced.frag
            src/qml_gui/Renderer/shaders/model_instanced_flat.frag
            src/qml_gui/Renderer/shaders/shadow_caster_instanced.vert
            src/qml_gui/Renderer/shaders/rhi_gizmo_lit.vert
            src/qml_gui/Renderer/shaders/rhi_gizmo_lit.frag
    )
    if(MSVC)
        # Use a full PDB when symbolicated crash dumps are requested.
        if(OWZX_ENABLE_PDB)
            target_compile_options(OWzxSlicer PRIVATE /Zi)
            target_link_options(OWzxSlicer PRIVATE /DEBUG:FULL)
        endif()
    endif()
    # Static libcurl(OpenSSL) and paho-mqtt both define SHA1 symbols.
    # MSVC needs /FORCE:MULTIPLE; GNU ld needs -Wl,--allow-multiple-definition.
    # Apple ld tolerates duplicate symbols in static archives by default and
    # modern ld-prime warns on obsolete -multiply_defined, so keep it empty.
    if(MSVC)
        target_link_options(OWzxSlicer PRIVATE /FORCE:MULTIPLE)
    else()
        if(APPLE)
            set(OWZX_ALLOW_MULTIDEF "")
        else()
            set(OWZX_ALLOW_MULTIDEF -Wl,--allow-multiple-definition)
        endif()
        if(OWZX_ALLOW_MULTIDEF)
            target_link_options(OWzxSlicer PRIVATE ${OWZX_ALLOW_MULTIDEF})
        endif()
    endif()
    foreach(_runtime_dll freetype.dll libmpfr-4.dll libgmp-10.dll qhull.dll qhull_p.dll qhull_r.dll)
        if(EXISTS "${DEPS_PREFIX}/bin/${_runtime_dll}")
            add_custom_command(TARGET OWzxSlicer POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    "${DEPS_PREFIX}/bin/${_runtime_dll}"
                    "$<TARGET_FILE_DIR:OWzxSlicer>/${_runtime_dll}")
        endif()
    endforeach()
    if(WIN32 AND LIBSLIC3R_FROM_SOURCE AND OWZX_OCCT_RUNTIME_DLLS)
        add_custom_command(TARGET OWzxSlicer POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                ${OWZX_OCCT_RUNTIME_DLLS} "$<TARGET_FILE_DIR:OWzxSlicer>/"
            COMMAND_EXPAND_LISTS VERBATIM)
    elseif(WIN32 AND NOT LIBSLIC3R_FROM_SOURCE)
        file(GLOB _occt_dlls "${DEPS_PREFIX}/bin/occt/TK*.dll")
        foreach(_occt_dll IN LISTS _occt_dlls)
            add_custom_command(TARGET OWzxSlicer POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    "${_occt_dll}" "$<TARGET_FILE_DIR:OWzxSlicer>/"
                VERBATIM)
        endforeach()
    endif()
    if(WIN32 AND FFMPEG_INCLUDE_DIR AND OWZX_FFMPEG_AVAILABLE)
        # Use the same installation as the linked import libraries.
        # The current OrcaSlicer dependency bundle uses bin; older bundles use bin/ffmpeg.
        set(_ffmpeg_dlls "")
        foreach(_component IN LISTS OWZX_FFMPEG_COMPONENTS)
            get_filename_component(_ffmpeg_lib_dir "${FFMPEG_${_component}_LIB}" DIRECTORY)
            get_filename_component(_ffmpeg_prefix "${_ffmpeg_lib_dir}" DIRECTORY)
            foreach(_ffmpeg_bin IN ITEMS "${_ffmpeg_prefix}/bin" "${_ffmpeg_prefix}/bin/ffmpeg")
                file(GLOB _ffmpeg_component_dlls
                    "${_ffmpeg_bin}/${_component}-*.dll"
                    "${_ffmpeg_bin}/${_component}.dll")
                if(_ffmpeg_component_dlls)
                    list(APPEND _ffmpeg_dlls ${_ffmpeg_component_dlls})
                    if(_component STREQUAL "avcodec")
                        file(GLOB _ffmpeg_resample_dlls
                            "${_ffmpeg_bin}/swresample-*.dll"
                            "${_ffmpeg_bin}/swresample.dll")
                        list(APPEND _ffmpeg_dlls ${_ffmpeg_resample_dlls})
                    endif()
                    break()
                endif()
            endforeach()
        endforeach()
        if(_ffmpeg_dlls)
            list(REMOVE_DUPLICATES _ffmpeg_dlls)
            add_custom_command(TARGET OWzxSlicer POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    ${_ffmpeg_dlls} "$<TARGET_FILE_DIR:OWzxSlicer>/"
                COMMAND_EXPAND_LISTS VERBATIM)
        endif()
    endif()
    # Note: paho-mqtt is linked statically (paho-mqtt3a-static.lib), no runtime DLL needed.
    # SliceService resolves engine metadata relative to the executable.
    # Standalone CLI, PerfBench and tests share one output directory. Copy
    # once per configuration, including CLI-only builds, without competing
    # POST_BUILD writers on Windows.
    set(_runtime_dir "${CMAKE_CURRENT_BINARY_DIR}")
    if(CMAKE_CONFIGURATION_TYPES)
        string(APPEND _runtime_dir "/$<CONFIG>")
    endif()
    set(_mixing_assets
        "${OWZX_UPSTREAM_ROOT}/resources/filament_mixing/standard_color_recipes.json"
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/filament_mixing/base_color_spectra.json"
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/filament_mixing/cie_d65_1931_2deg.csv"
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/filament_mixing/SOURCES.md")
    add_custom_target(owzx_engine_metadata
        COMMAND ${CMAKE_COMMAND} -E make_directory "${_runtime_dir}/resources/filament_mixing"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            ${_mixing_assets} "${_runtime_dir}/resources/filament_mixing"
        COMMAND ${CMAKE_COMMAND} -E copy_directory
            "${OWZX_UPSTREAM_ROOT}/resources/info" "${_runtime_dir}/resources/info"
        COMMAND ${CMAKE_COMMAND} -E copy_directory
            "${OWZX_UPSTREAM_ROOT}/resources/handy_models" "${_runtime_dir}/resources/handy_models"
        VERBATIM)
    if(WIN32)
        # Development builds and installed binaries use the same resource path.
        add_custom_command(TARGET owzx_engine_metadata POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E make_directory "${_runtime_dir}/resources/scripts/cad"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${CMAKE_CURRENT_SOURCE_DIR}/scripts/cad/vibe_reconstruct.py"
                "${_runtime_dir}/resources/scripts/cad/vibe_reconstruct.py"
            VERBATIM)
    endif()
    add_dependencies(owzx_app_core owzx_engine_metadata)
    if(APPLE)
        set_property(TARGET OWzxSlicer APPEND PROPERTY LINK_DEPENDS ${_mixing_assets})
        add_custom_command(TARGET OWzxSlicer POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_directory
                "${OWZX_UPSTREAM_ROOT}/resources/info"
                "$<TARGET_FILE_DIR:OWzxSlicer>/resources/info"
            COMMAND ${CMAKE_COMMAND} -E copy_directory
                "${OWZX_UPSTREAM_ROOT}/resources/handy_models"
                "$<TARGET_FILE_DIR:OWzxSlicer>/resources/handy_models"
            COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:OWzxSlicer>/resources/filament_mixing"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                ${_mixing_assets} "$<TARGET_FILE_DIR:OWzxSlicer>/resources/filament_mixing"
            VERBATIM)
    endif()

if(WIN32)
    set_target_properties(OWzxSlicer PROPERTIES WIN32_EXECUTABLE TRUE)
endif()

# OWZX-ASAN: instrument the app sources (object lib + exe) so heap
# corruption reports point at the culprit access. Qt6/third-party DLLs are
# uninstrumented by design. Requires a relink; pair with OWZX_ENABLE_PDB.
# The STL annotation defines keep LNK2038 consistent with the
# uninstrumented third-party libs (mcut/libslic3r objs record 0); core
# ASan malloc/free interception + quarantine stay fully active.
if(OWZX_ENABLE_ASAN AND MSVC)
    target_compile_options(owzx_app_core PRIVATE /fsanitize=address /Zi)
    target_compile_options(OWzxSlicer PRIVATE /fsanitize=address /Zi)
    target_compile_definitions(owzx_app_core PRIVATE
        _DISABLE_STRING_ANNOTATION _DISABLE_VECTOR_ANNOTATION)
    target_compile_definitions(OWzxSlicer PRIVATE
        _DISABLE_STRING_ANNOTATION _DISABLE_VECTOR_ANNOTATION)
    target_link_options(OWzxSlicer PRIVATE /fsanitize=address)
    target_link_options(OWzxSlicer PRIVATE /DEBUG)
endif()

# ── Tests ──────────────────────────────────────────────────────────────────
if(BUILD_TESTING)
    # Ensure Qt DLLs are on PATH when running tests via ctest
    get_target_property(_qt6_core_location Qt6::Core LOCATION)
    get_filename_component(_qt6_bin_dir "${_qt6_core_location}" DIRECTORY)
    # PATH separator is ":" on Unix and ";" on Windows. A raw ";" used inside
    # the quoted ENVIRONMENT value is CMake's list separator: it silently
    # split the property into two entries, leaving tests with a Qt-bin-only
    # PATH (QStandardPaths::findExecutable, e.g. "echo" in the AI CLI backend
    # tests, then finds nothing). Escape the inherited PATH's own separators
    # on Windows so the value stays a single ENVIRONMENT list element.
    if(WIN32)
        string(REPLACE ";" "\\;" _owzx_inherited_path "$ENV{PATH}")
        set(_owzx_path_sep "\\;")
    else()
        set(_owzx_inherited_path "$ENV{PATH}")
        set(_owzx_path_sep ":")
    endif()

    qt_add_executable(E2EWorkflowTests tests/E2EWorkflowTests.cpp
        src/qml_gui/qml_assets.qrc
    )
    # owzx_qml: hosts the BackendContext symbols since S8 (moved out of
    # owzx_app_core into the QML module target).
    target_link_libraries(E2EWorkflowTests PRIVATE owzx_app_core owzx_qml
        Qt6::Qml Qt6::Quick Qt6::QuickControls2 Qt6::OpenGL Qt6::Concurrent Qt6::Network Qt6::Test
    )
    # Same shared-SHA1 duplicate definitions as OWzxSlicer above (audit Q4).
    if(MSVC)
        target_link_options(E2EWorkflowTests PRIVATE /FORCE:MULTIPLE)
    else()
        target_link_options(E2EWorkflowTests PRIVATE ${OWZX_ALLOW_MULTIDEF})
    endif()
    add_test(NAME E2EWorkflowTests COMMAND E2EWorkflowTests)
    set_tests_properties(E2EWorkflowTests PROPERTIES
        ENVIRONMENT "PATH=${_qt6_bin_dir}${_owzx_path_sep}${_owzx_inherited_path}"
    )

    qt_add_executable(ViewModelSmokeTests tests/ViewModelSmokeTests.cpp
        src/qml_gui/qml_assets.qrc
    )
    # The ~12k-line test TU at /O2 needs more compiler heap than this machine
    # reliably has while other workloads (WSL) hold memory: cl C1060 "out of
    # heap space". Tests do not need optimisation; /Od keeps the compile small.
    if(MSVC)
        set_source_files_properties(tests/ViewModelSmokeTests.cpp PROPERTIES COMPILE_OPTIONS "/Od;/Ob0")
    endif()
    # AUTOMOC fix (v3.0 retrospective): single-file tests with cpp-internal
    # Q_OBJECT have weak moc dependency tracking — adding a new slot to the
    # .cpp doesn't reliably re-run AUTOMOC, so the test binary uses stale moc
    # metadata and the new test silently doesn't execute. CMake's
    # CMAKE_AUTOMOC_DEPEND_FILTERS doesn't cover cpp-internal Q_OBJECT; the
    # robust fix is to re-run cmake configure (which re-scans AUTOMOC) after
    # editing the test class. The canonical verify script does this; for
    # incremental builds, delete the autogen timestamp before building:
    #   rm build/ViewModelSmokeTests_autogen/timestamp
    target_link_libraries(ViewModelSmokeTests PRIVATE owzx_app_core owzx_qml
        Qt6::Qml Qt6::Quick Qt6::QuickControls2 Qt6::OpenGL Qt6::Concurrent Qt6::Network Qt6::Test
    )
    if(MSVC)
        target_link_options(ViewModelSmokeTests PRIVATE /FORCE:MULTIPLE)
    else()
        target_link_options(ViewModelSmokeTests PRIVATE ${OWZX_ALLOW_MULTIDEF})
    endif()
    add_test(NAME ViewModelSmokeTests COMMAND ViewModelSmokeTests)
    set_tests_properties(ViewModelSmokeTests PROPERTIES
        ENVIRONMENT "PATH=${_qt6_bin_dir}${_owzx_path_sep}${_owzx_inherited_path}"
    )

    # Real archive round trips and asynchronous GUI project transactions.
    qt_add_executable(ProjectIdentityTests tests/ProjectIdentityTests.cpp
        src/qml_gui/qml_assets.qrc
    )
    target_link_libraries(ProjectIdentityTests PRIVATE owzx_app_core owzx_qml
        Qt6::Qml Qt6::Quick Qt6::QuickControls2 Qt6::OpenGL Qt6::Concurrent Qt6::Network Qt6::Test
    )
    if(MSVC)
        target_link_options(ProjectIdentityTests PRIVATE /FORCE:MULTIPLE)
    else()
        target_link_options(ProjectIdentityTests PRIVATE ${OWZX_ALLOW_MULTIDEF})
    endif()
    add_test(NAME ProjectIdentityTests COMMAND ProjectIdentityTests)
    set_tests_properties(ProjectIdentityTests PROPERTIES
        ENVIRONMENT "PATH=${_qt6_bin_dir}${_owzx_path_sep}${_owzx_inherited_path}"
    )

    qt_add_executable(ProjectDirtyStateTests tests/ProjectDirtyStateTests.cpp
        src/qml_gui/qml_assets.qrc
    )
    target_link_libraries(ProjectDirtyStateTests PRIVATE owzx_app_core owzx_qml
        Qt6::Qml Qt6::Quick Qt6::QuickControls2 Qt6::OpenGL Qt6::Concurrent Qt6::Network Qt6::Test
    )
    if(MSVC)
        target_link_options(ProjectDirtyStateTests PRIVATE /FORCE:MULTIPLE)
    else()
        target_link_options(ProjectDirtyStateTests PRIVATE ${OWZX_ALLOW_MULTIDEF})
    endif()
    add_test(NAME ProjectDirtyStateTests COMMAND ProjectDirtyStateTests)
    set_tests_properties(ProjectDirtyStateTests PROPERTIES
        ENVIRONMENT "PATH=${_qt6_bin_dir}${_owzx_path_sep}${_owzx_inherited_path}"
    )

    # PA pattern auto-split regression (upstream Plater::_calib_pa_pattern):
    # real multi-plate calibration slices through the production
    # CalibrationService entry, the single-plate counter-proof, exclusion
    # zones and fail-closed paths. Same link set as ViewModelSmokeTests
    # (owzx_app_core carries HAS_LIBSLIC3R; owzx_qml hosts BackendContext).
    qt_add_executable(PaPatternMultiPlateTests tests/PaPatternMultiPlateTests.cpp
        src/qml_gui/qml_assets.qrc
    )
    target_link_libraries(PaPatternMultiPlateTests PRIVATE owzx_app_core owzx_qml
        Qt6::Qml Qt6::Quick Qt6::QuickControls2 Qt6::OpenGL Qt6::Concurrent Qt6::Network Qt6::Test
    )
    if(MSVC)
        target_link_options(PaPatternMultiPlateTests PRIVATE /FORCE:MULTIPLE)
    else()
        target_link_options(PaPatternMultiPlateTests PRIVATE ${OWZX_ALLOW_MULTIDEF})
    endif()
    add_test(NAME PaPatternMultiPlateTests COMMAND PaPatternMultiPlateTests)
    set_tests_properties(PaPatternMultiPlateTests PROPERTIES
        ENVIRONMENT "PATH=${_qt6_bin_dir}${_owzx_path_sep}${_owzx_inherited_path}"
    )

    qt_add_executable(PresetWriteConflictTests tests/PresetWriteConflictTests.cpp)
    target_link_libraries(PresetWriteConflictTests PRIVATE owzx_app_core Qt6::Core Qt6::Gui Qt6::Test)
    if(MSVC)
        target_link_options(PresetWriteConflictTests PRIVATE /FORCE:MULTIPLE)
    else()
        target_link_options(PresetWriteConflictTests PRIVATE ${OWZX_ALLOW_MULTIDEF})
    endif()
    add_test(NAME PresetWriteConflictTests COMMAND PresetWriteConflictTests)
    set_tests_properties(PresetWriteConflictTests PROPERTIES
        ENVIRONMENT "PATH=${_qt6_bin_dir}${_owzx_path_sep}${_owzx_inherited_path}"
    )

    qt_add_executable(MeshRepairTransactionTests tests/MeshRepairTransactionTests.cpp
        src/qml_gui/qml_assets.qrc
        src/qml_gui/qml_web.qrc
    )
    target_link_libraries(MeshRepairTransactionTests PRIVATE owzx_app_core owzx_qml
        Qt6::Qml Qt6::Quick Qt6::QuickControls2 Qt6::OpenGL Qt6::Concurrent Qt6::Network Qt6::Test
    )
    if(MSVC)
        target_link_options(MeshRepairTransactionTests PRIVATE /FORCE:MULTIPLE)
    else()
        target_link_options(MeshRepairTransactionTests PRIVATE ${OWZX_ALLOW_MULTIDEF})
    endif()
    add_test(NAME MeshRepairTransactionTests COMMAND MeshRepairTransactionTests)
    set_tests_properties(MeshRepairTransactionTests PROPERTIES
        ENVIRONMENT "PATH=${_qt6_bin_dir}${_owzx_path_sep}${_owzx_inherited_path}"
    )

    # X1 (2026-10-15): 服务接口缝接口级单测——mock 实现数据面窄接口
    # (IDeviceDataPlane/ICloudDataPlane/ICameraStreamService)、手写替身可注入、
    # 真发送链路 provenance 契约（demo 条目绝不成为 FTP/MQTT 目标 host）、
    # MQTT 上游式 TLS URI、相机流事件驱动/协作取消。只链 owzx_app_core
    # （服务与 CameraStream/MqttClient/FtpUploader 均在其中），无需 owzx_qml。
    qt_add_executable(ServiceSeamTests tests/ServiceSeamTests.cpp)
    target_link_libraries(ServiceSeamTests PRIVATE owzx_app_core
        Qt6::Core Qt6::Gui Qt6::Test
    )
    # Same shared-SHA1 duplicate definitions as ViewModelSmokeTests above
    # (paho-mqtt static + libcrypto both define SHA1_*; audit Q4).
    if(MSVC)
        target_link_options(ServiceSeamTests PRIVATE /FORCE:MULTIPLE)
    else()
        target_link_options(ServiceSeamTests PRIVATE ${OWZX_ALLOW_MULTIDEF})
    endif()
    add_test(NAME ServiceSeamTests COMMAND ServiceSeamTests)
    set_tests_properties(ServiceSeamTests PROPERTIES
        ENVIRONMENT "PATH=${_qt6_bin_dir}${_owzx_path_sep}${_owzx_inherited_path}"
    )

    foreach(mix_suite IN ITEMS ColorRecipeTests ObjColorMappingTests MixedFilamentArchiveTests
                               MixedPreviewToolTests PreviewColorEventTests)
        qt_add_executable(${mix_suite} tests/${mix_suite}.cpp)
        target_link_libraries(${mix_suite} PRIVATE owzx_app_core Qt6::Test)
        target_compile_definitions(${mix_suite} PRIVATE QT_TESTCASE_SOURCEDIR="${CMAKE_SOURCE_DIR}")
        if(MSVC)
            target_link_options(${mix_suite} PRIVATE /FORCE:MULTIPLE)
        else()
            target_link_options(${mix_suite} PRIVATE ${OWZX_ALLOW_MULTIDEF})
        endif()
        add_test(NAME ${mix_suite} COMMAND ${mix_suite})
        set_tests_properties(${mix_suite} PROPERTIES
            ENVIRONMENT "PATH=${_qt6_bin_dir}${_owzx_path_sep}${_owzx_inherited_path}"
            TIMEOUT 300)
    endforeach()

    # 创想云配置层与 HTTP 封装单测（feature/cloud-model-library M1）：
    # 端点矩阵/请求头协议/语言索引/UA/DUID 离线断言 +
    # CloudHttpClient 对 127.0.0.1 回环 stub 的 GET/POST/超时/HTTP 错误。
    # 不发任何外网请求。只链 owzx_app_core，需要 Qt6::Network。
    qt_add_executable(CrealityCloudConfigTests tests/CrealityCloudConfigTests.cpp)
    target_link_libraries(CrealityCloudConfigTests PRIVATE owzx_app_core
        Qt6::Core Qt6::Gui Qt6::Network Qt6::Test
    )
    if(MSVC)
        target_link_options(CrealityCloudConfigTests PRIVATE /FORCE:MULTIPLE)
    else()
        target_link_options(CrealityCloudConfigTests PRIVATE ${OWZX_ALLOW_MULTIDEF})
    endif()
    add_test(NAME CrealityCloudConfigTests COMMAND CrealityCloudConfigTests)
    set_tests_properties(CrealityCloudConfigTests PROPERTIES
        ENVIRONMENT "PATH=${_qt6_bin_dir}${_owzx_path_sep}${_owzx_inherited_path}"
    )

    # 创想云账号面单测（feature/cloud-model-library M2）：OAuthCallbackServer
    # 回环取码 + CrealityAuthService 完整令牌交换（本地 token stub，隔离
    # QSettings）+ CrealityCloudService 诚实契约（密码登录失败指引/设备面
    # 空置/同步面空闲/账号面委托）。不发任何外网请求。
    qt_add_executable(CrealityCloudServiceTests tests/CrealityCloudServiceTests.cpp)
    target_link_libraries(CrealityCloudServiceTests PRIVATE owzx_app_core
        Qt6::Core Qt6::Gui Qt6::Network Qt6::Test
    )
    if(MSVC)
        target_link_options(CrealityCloudServiceTests PRIVATE /FORCE:MULTIPLE)
    else()
        target_link_options(CrealityCloudServiceTests PRIVATE ${OWZX_ALLOW_MULTIDEF})
    endif()
    add_test(NAME CrealityCloudServiceTests COMMAND CrealityCloudServiceTests)
    set_tests_properties(CrealityCloudServiceTests PROPERTIES
        ENVIRONMENT "PATH=${_qt6_bin_dir}${_owzx_path_sep}${_owzx_inherited_path}"
    )

    # 云模型下载器单测（feature/cloud-model-library M4）：回环 HTTP stub 上的
    # 落盘/进度/重名 (n) 规则/取消清理/状态 JSON。不发任何外网请求。
    qt_add_executable(ModelDownloadServiceTests tests/ModelDownloadServiceTests.cpp)
    target_link_libraries(ModelDownloadServiceTests PRIVATE owzx_app_core
        Qt6::Core Qt6::Gui Qt6::Network Qt6::Test
    )
    if(MSVC)
        target_link_options(ModelDownloadServiceTests PRIVATE /FORCE:MULTIPLE)
    else()
        target_link_options(ModelDownloadServiceTests PRIVATE ${OWZX_ALLOW_MULTIDEF})
    endif()
    add_test(NAME ModelDownloadServiceTests COMMAND ModelDownloadServiceTests)
    set_tests_properties(ModelDownloadServiceTests PROPERTIES
        ENVIRONMENT "PATH=${_qt6_bin_dir}${_owzx_path_sep}${_owzx_inherited_path}"
    )

    # LAN 发现/探测单测（feature/lan-printers L1）：合成 mDNS 报文解析、
    # /info 探测（回环 stub，HTTPS 失败回退 HTTP）、老机型 ssid 判定、
    # 纯 parseInfoBody 形状。不发任何外网请求。
    qt_add_executable(LanDiscoveryTests tests/LanDiscoveryTests.cpp)
    target_link_libraries(LanDiscoveryTests PRIVATE owzx_app_core
        Qt6::Core Qt6::Gui Qt6::Network Qt6::Test
    )
    if(MSVC)
        target_link_options(LanDiscoveryTests PRIVATE /FORCE:MULTIPLE)
    else()
        target_link_options(LanDiscoveryTests PRIVATE ${OWZX_ALLOW_MULTIDEF})
    endif()
    add_test(NAME LanDiscoveryTests COMMAND LanDiscoveryTests)
    set_tests_properties(LanDiscoveryTests PROPERTIES
        ENVIRONMENT "PATH=${_qt6_bin_dir}${_owzx_path_sep}${_owzx_inherited_path}"
    )

    # LAN 设备服务单测（feature/lan-printers L2）：持久化往返、未连接诚实
    # 语义（控制无副作用/发送失败必报）、Moonraker 上传+启动全链（回环 stub）。
    # 不发任何外网请求。
    qt_add_executable(MoonrakerDeviceServiceTests tests/MoonrakerDeviceServiceTests.cpp)
    target_link_libraries(MoonrakerDeviceServiceTests PRIVATE owzx_app_core
        Qt6::Core Qt6::Gui Qt6::Network Qt6::Test
    )
    if(MSVC)
        target_link_options(MoonrakerDeviceServiceTests PRIVATE /FORCE:MULTIPLE)
    else()
        target_link_options(MoonrakerDeviceServiceTests PRIVATE ${OWZX_ALLOW_MULTIDEF})
    endif()
    add_test(NAME MoonrakerDeviceServiceTests COMMAND MoonrakerDeviceServiceTests)
    set_tests_properties(MoonrakerDeviceServiceTests PROPERTIES
        ENVIRONMENT "PATH=${_qt6_bin_dir}${_owzx_path_sep}${_owzx_inherited_path}"
    )

    # 5.2 Print Host batch A/B: the 17-row capability table vs the live
    # engine host_type def, the dialog form <-> printer preset binding, and
    # the D1 async clients + upload queue over the loopback stub (no
    # external network).
    qt_add_executable(PrintHostServiceTests tests/PrintHostServiceTests.cpp
        tests/PrintHostStubServer.h)
    target_link_libraries(PrintHostServiceTests PRIVATE owzx_app_core
        Qt6::Core Qt6::Gui Qt6::Network Qt6::Test
    )
    if(MSVC)
        target_link_options(PrintHostServiceTests PRIVATE /FORCE:MULTIPLE)
    else()
        target_link_options(PrintHostServiceTests PRIVATE ${OWZX_ALLOW_MULTIDEF})
    endif()
    add_test(NAME PrintHostServiceTests COMMAND PrintHostServiceTests)
    set_tests_properties(PrintHostServiceTests PROPERTIES
        ENVIRONMENT "PATH=${_qt6_bin_dir}${_owzx_path_sep}${_owzx_inherited_path}"
    )

    # Isolated tool permissions and real CAD sandbox/lifetime checks.
    qt_add_executable(AiToolSafetyTests tests/AiToolSafetyTests.cpp)
    target_link_libraries(AiToolSafetyTests PRIVATE owzx_app_core
        Qt6::Concurrent Qt6::Network Qt6::Test
    )
    if(MSVC)
        target_link_options(AiToolSafetyTests PRIVATE /FORCE:MULTIPLE)
    else()
        target_link_options(AiToolSafetyTests PRIVATE ${OWZX_ALLOW_MULTIDEF})
    endif()
    add_test(NAME AiToolSafetyTests COMMAND AiToolSafetyTests)
    set_tests_properties(AiToolSafetyTests PROPERTIES
        ENVIRONMENT "PATH=${_qt6_bin_dir}${_owzx_path_sep}${_owzx_inherited_path}"
        TIMEOUT 300
    )

    qt_add_executable(LocalAiTests tests/LocalAiTests.cpp)
    target_link_libraries(LocalAiTests PRIVATE owzx_app_core
        Qt6::Concurrent Qt6::Network Qt6::Test
    )
    if(MSVC)
        target_link_options(LocalAiTests PRIVATE /FORCE:MULTIPLE)
    else()
        target_link_options(LocalAiTests PRIVATE ${OWZX_ALLOW_MULTIDEF})
    endif()
    add_test(NAME LocalAiTests COMMAND LocalAiTests)
    set_tests_properties(LocalAiTests PROPERTIES
        ENVIRONMENT "PATH=${_qt6_bin_dir}${_owzx_path_sep}${_owzx_inherited_path}"
        TIMEOUT 300
    )

    # AI 控制面回归（OWzx-only，docs/ai-control.md）：headless 服务栈 +
    # AppToolRegistry + McpHttpServer（本地 socket 全链路）。
    qt_add_executable(AppToolTests tests/AppToolTests.cpp)
    target_link_libraries(AppToolTests PRIVATE owzx_app_core
        Qt6::Concurrent Qt6::Network Qt6::Test
    )
    target_compile_definitions(AppToolTests PRIVATE
        QT_TESTCASE_SOURCEDIR="${CMAKE_SOURCE_DIR}"
    )
    if(MSVC)
        target_link_options(AppToolTests PRIVATE /FORCE:MULTIPLE)
    else()
        target_link_options(AppToolTests PRIVATE ${OWZX_ALLOW_MULTIDEF})
    endif()
    add_test(NAME AppToolTests COMMAND AppToolTests)
    set_tests_properties(AppToolTests PROPERTIES
        ENVIRONMENT "PATH=${_qt6_bin_dir}${_owzx_path_sep}${_owzx_inherited_path}"
        TIMEOUT 120
    )

    qt_add_executable(SliceFailureLifecycleTests tests/SliceFailureLifecycleTests.cpp)
    target_link_libraries(SliceFailureLifecycleTests PRIVATE owzx_app_core
        Qt6::Concurrent Qt6::Network Qt6::Test
    )
    if(MSVC)
        target_link_options(SliceFailureLifecycleTests PRIVATE /FORCE:MULTIPLE)
    else()
        target_link_options(SliceFailureLifecycleTests PRIVATE ${OWZX_ALLOW_MULTIDEF})
    endif()
    add_test(NAME SliceFailureLifecycleTests COMMAND SliceFailureLifecycleTests)
    set_tests_properties(SliceFailureLifecycleTests PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;PATH=${_qt6_bin_dir}${_owzx_path_sep}${_owzx_inherited_path}"
        TIMEOUT 300
    )

    qt_add_executable(SliceFreshnessTests tests/SliceFreshnessTests.cpp)
    target_link_libraries(SliceFreshnessTests PRIVATE owzx_app_core owzx_qml
        Qt6::Qml Qt6::Quick Qt6::QuickControls2 Qt6::OpenGL Qt6::Concurrent Qt6::Network Qt6::Test
    )
    target_compile_definitions(SliceFreshnessTests PRIVATE
        QT_TESTCASE_SOURCEDIR="${CMAKE_SOURCE_DIR}"
    )
    if(MSVC)
        target_link_options(SliceFreshnessTests PRIVATE /FORCE:MULTIPLE)
    else()
        target_link_options(SliceFreshnessTests PRIVATE ${OWZX_ALLOW_MULTIDEF})
    endif()
    add_test(NAME SliceFreshnessTests COMMAND SliceFreshnessTests)
    set_tests_properties(SliceFreshnessTests PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;PATH=${_qt6_bin_dir}${_owzx_path_sep}${_owzx_inherited_path}"
        TIMEOUT 600
    )

    qt_add_executable(SliceExportSafetyTests tests/SliceExportSafetyTests.cpp)
    target_link_libraries(SliceExportSafetyTests PRIVATE owzx_app_core
        Qt6::Concurrent Qt6::Network Qt6::Test
    )
    target_compile_definitions(SliceExportSafetyTests PRIVATE
        QT_TESTCASE_SOURCEDIR="${CMAKE_SOURCE_DIR}"
    )
    if(MSVC)
        target_link_options(SliceExportSafetyTests PRIVATE /FORCE:MULTIPLE)
    else()
        target_link_options(SliceExportSafetyTests PRIVATE ${OWZX_ALLOW_MULTIDEF})
    endif()
    add_test(NAME SliceExportSafetyTests COMMAND SliceExportSafetyTests)
    set_tests_properties(SliceExportSafetyTests PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;PATH=${_qt6_bin_dir}${_owzx_path_sep}${_owzx_inherited_path}"
        TIMEOUT 600
    )

    qt_add_executable(VibeGeometryTests tests/VibeGeometryTests.cpp)
    target_link_libraries(VibeGeometryTests PRIVATE owzx_app_core
        Qt6::Concurrent Qt6::Network Qt6::Test
    )
    target_compile_definitions(VibeGeometryTests PRIVATE
        QT_TESTCASE_SOURCEDIR="${CMAKE_SOURCE_DIR}"
    )
    if(MSVC)
        target_link_options(VibeGeometryTests PRIVATE /FORCE:MULTIPLE)
    else()
        target_link_options(VibeGeometryTests PRIVATE ${OWZX_ALLOW_MULTIDEF})
    endif()
    add_test(NAME VibeGeometryTests COMMAND VibeGeometryTests)
    set_tests_properties(VibeGeometryTests PROPERTIES
        ENVIRONMENT "PATH=${_qt6_bin_dir}${_owzx_path_sep}${_owzx_inherited_path}"
        TIMEOUT 120
    )

    foreach(vibe_suite IN ITEMS VibeVisionTests VibePoseTests VibeSemanticTests)
        qt_add_executable(${vibe_suite} tests/${vibe_suite}.cpp)
        target_link_libraries(${vibe_suite} PRIVATE owzx_app_core
            Qt6::Concurrent Qt6::Network Qt6::Test
        )
        target_compile_definitions(${vibe_suite} PRIVATE
            QT_TESTCASE_SOURCEDIR="${CMAKE_SOURCE_DIR}"
        )
        if(MSVC)
            target_link_options(${vibe_suite} PRIVATE /FORCE:MULTIPLE)
        else()
            target_link_options(${vibe_suite} PRIVATE ${OWZX_ALLOW_MULTIDEF})
        endif()
        add_test(NAME ${vibe_suite} COMMAND ${vibe_suite})
        set_tests_properties(${vibe_suite} PROPERTIES
            ENVIRONMENT "PATH=${_qt6_bin_dir}${_owzx_path_sep}${_owzx_inherited_path}"
            TIMEOUT 120
        )
    endforeach()

    qt_add_executable(QmlUiAuditTests tests/QmlUiAuditTests.cpp)
    target_link_libraries(QmlUiAuditTests PRIVATE Qt6::Test)
    target_compile_definitions(QmlUiAuditTests PRIVATE
        QT_TESTCASE_SOURCEDIR="${CMAKE_SOURCE_DIR}"
    )
    add_test(NAME QmlUiAuditTests COMMAND QmlUiAuditTests)
    set_tests_properties(QmlUiAuditTests PROPERTIES
        ENVIRONMENT "PATH=${_qt6_bin_dir}${_owzx_path_sep}${_owzx_inherited_path}"
    )

    # Q14 (audit 2026-10-10 ④): QML behavior smoke suite — the first engine-
    # instantiated QML coverage (QmlUiAuditTests above is source-string locks
    # only). Embeds the SAME QML module + asset/web resources OWzxSlicer.exe
    # ships (main.qml, 10 pages, dialogs, components/controls/panels, assets
    # incl. fonts, the /qtquickcontrols2.conf pin and web chat assets) via the
    # shared owzx_qml target so the suite exercises the shipped tree, not a
    # copy. Runs under the minimal QPA platform (no window exposure -> no
    # scene-graph render; see tests/QmlSmokeTests.cpp header). This is the
    # S1/X2 behavioral safety net; suite count 12 -> 13 in the canonical
    # verify.
    qt_add_executable(QmlSmokeTests tests/QmlSmokeTests.cpp
        # Same non-QML resource manifests the exe embeds (assets incl. fonts,
        # the /qtquickcontrols2.conf pin, web chat) — the QML module tree
        # itself comes from the shared owzx_qml target.
        src/qml_gui/qml_assets.qrc
        src/qml_gui/qml_web.qrc
    )
    target_link_libraries(QmlSmokeTests PRIVATE owzx_app_core owzx_qml
        Qt6::Qml Qt6::Quick Qt6::QuickControls2 Qt6::OpenGL Qt6::Concurrent Qt6::Network Qt6::Test
    )
    # Same shared-SHA1 duplicate definitions as OWzxSlicer above (audit Q4).
    if(MSVC)
        target_link_options(QmlSmokeTests PRIVATE /FORCE:MULTIPLE)
    else()
        target_link_options(QmlSmokeTests PRIVATE ${OWZX_ALLOW_MULTIDEF})
    endif()
    # The test runs beside the DEPLOYED Qt6Core.dll (build/), whose relocated
    # QLibraryInfo prefix is build/ itself — so the minimal/offscreen QPA
    # plugins that windeployqt never deploys are invisible unless the Qt
    # INSTALL's plugins/platforms dir is handed to the test explicitly
    # (forward-slash path: no backslash escaping in the C++ string literal).
    get_filename_component(_qt6_platform_plugin_dir
        "${_qt6_bin_dir}/../plugins/platforms" ABSOLUTE)
    target_compile_definitions(QmlSmokeTests PRIVATE
        OWZX_QT_PLATFORM_PLUGIN_DIR="${_qt6_platform_plugin_dir}"
    )
    add_test(NAME QmlSmokeTests COMMAND QmlSmokeTests)
    set_tests_properties(QmlSmokeTests PROPERTIES
        ENVIRONMENT "PATH=${_qt6_bin_dir}${_owzx_path_sep}${_owzx_inherited_path}"
        TIMEOUT 300
    )

    # Cross-platform offscreen interactive UI & geometry contract suite: renders
    # BBLTopbar, opened CxComboBox popups, opened modal CxDialogs, and
    # SettingsDialog under offscreen QPA + Qt Quick software backend on both
    # macOS and Windows. Asserts live scene-graph geometry/style/interaction
    # contracts (no OS-specific font baseline drift) and optionally dumps real
    # grabWindow() PNGs when OWZX_UI_SHOTS_DIR is set.
    qt_add_executable(QmlInteractiveUiTests tests/QmlInteractiveUiTests.cpp
        tests/VibePoseDepthTests.cpp
        tests/VibePoseFixture.h
        tests/VibePlacementTests.cpp
        src/qml_gui/qml_assets.qrc
        src/qml_gui/qml_web.qrc
    )
    target_link_libraries(QmlInteractiveUiTests PRIVATE owzx_app_core owzx_qml owzx_viewport_shaders
        Qt6::Qml Qt6::Quick Qt6::QuickControls2 Qt6::OpenGL Qt6::Concurrent Qt6::Network Qt6::Test
    )
    if(MSVC)
        target_link_options(QmlInteractiveUiTests PRIVATE /FORCE:MULTIPLE)
    else()
        target_link_options(QmlInteractiveUiTests PRIVATE ${OWZX_ALLOW_MULTIDEF})
    endif()
    target_compile_definitions(QmlInteractiveUiTests PRIVATE
        OWZX_QT_PLATFORM_PLUGIN_DIR="${_qt6_platform_plugin_dir}"
    )
    add_test(NAME QmlInteractiveUiTests COMMAND QmlInteractiveUiTests)
    set_tests_properties(QmlInteractiveUiTests PROPERTIES
        ENVIRONMENT "PATH=${_qt6_bin_dir}${_owzx_path_sep}${_owzx_inherited_path}"
        TIMEOUT 300
    )

    # The isolated vehicle runtime is optional. When present, drive the
    # both production QML paths with different synthetic proportions.
    if(DEFINED ENV{OWZX_VEHICLE_PYTHON})
        set(_vehicle_python "$ENV{OWZX_VEHICLE_PYTHON}")
    elseif(WIN32)
        set(_vehicle_python "$ENV{USERPROFILE}/.cache/owzx-vehicle-fit/Scripts/python.exe")
    else()
        set(_vehicle_python "$ENV{HOME}/.cache/owzx-vehicle-fit/bin/python")
    endif()
    if(EXISTS "${_vehicle_python}")
        add_test(NAME VehicleFitTests
            COMMAND ${CMAKE_COMMAND} -E env "OWZX_FIT_QT_TEST=$<TARGET_FILE:QmlInteractiveUiTests>"
                "${_vehicle_python}" -I -B "${CMAKE_SOURCE_DIR}/tests/cad/vehicle_fit_checks.py")
        set_tests_properties(VehicleFitTests PROPERTIES
            ENVIRONMENT "PATH=${_qt6_bin_dir}${_owzx_path_sep}${_owzx_inherited_path}"
            TIMEOUT 420 RUN_SERIAL TRUE)
        add_test(NAME VehiclePanelTests COMMAND "${_vehicle_python}" -I -B
            "${CMAKE_SOURCE_DIR}/tests/cad/test_panel_parts.py")
        set_tests_properties(VehiclePanelTests PROPERTIES TIMEOUT 120 RUN_SERIAL TRUE)
    endif()

    # The production build123d sandbox requires macOS process isolation.
    if(APPLE)
        qt_add_executable(CadEditPersistenceTests tests/CadEditPersistenceTests.cpp)
        target_link_libraries(CadEditPersistenceTests PRIVATE owzx_app_core
            Qt6::Concurrent Qt6::Network Qt6::Test miniz_from_source)
        target_link_options(CadEditPersistenceTests PRIVATE ${OWZX_ALLOW_MULTIDEF})
        add_test(NAME CadEditPersistenceTests COMMAND CadEditPersistenceTests)
        set_tests_properties(CadEditPersistenceTests PROPERTIES
            ENVIRONMENT "PATH=${_qt6_bin_dir}${_owzx_path_sep}${_owzx_inherited_path}"
            TIMEOUT 360)
        qt_add_executable(CadCardInteractionTests tests/CadCardInteractionTests.cpp
            src/qml_gui/qml_assets.qrc
            src/qml_gui/qml_web.qrc
        )
        target_link_libraries(CadCardInteractionTests PRIVATE
            owzx_app_core owzx_qml owzx_viewport_shaders
            Qt6::Qml Qt6::Quick Qt6::QuickControls2 Qt6::OpenGL Qt6::Concurrent Qt6::Network Qt6::Test
        )
        target_link_options(CadCardInteractionTests PRIVATE ${OWZX_ALLOW_MULTIDEF})
        add_test(NAME CadCardInteractionTests COMMAND CadCardInteractionTests)
        set_tests_properties(CadCardInteractionTests PROPERTIES
            ENVIRONMENT "PATH=${_qt6_bin_dir}${_owzx_path_sep}${_owzx_inherited_path}"
            TIMEOUT 300
        )
    endif()

    # X4 (audit 2026-10-10 ④): visual regression suite — the first automated
    # visual-truth gate. Renders the key pages at a fixed 1440x900 viewport
    # under offscreen QPA + Qt Quick software backend and compares each grab
    # against the committed baselines in tests/visual_baseline/ (per-pixel
    # tolerance + mismatch-fraction budget; stability hooks freeze timers/
    # animations and require a byte-exact double grab). The long-dormant
    # ENABLE_VISUAL_REGRESSION option finally gates something real: OFF
    # removes the target, and the canonical verify script pins the option ON
    # and runs the suite as a blocking stage. Baselines are written ONLY by an
    # explicit developer run (OWZX_VISREG_UPDATE_BASELINE=1) — the gate never
    # self-heals; see tests/visual_baseline/README.md for the update process.
    if(ENABLE_VISUAL_REGRESSION)
        qt_add_executable(VisualRegressionTests tests/VisualRegressionTests.cpp
            # Same non-QML resource manifests the exe embeds (assets incl.
            # fonts, the /qtquickcontrols2.conf pin, web chat) — the QML
            # module tree itself comes from the shared owzx_qml target.
            src/qml_gui/qml_assets.qrc
            src/qml_gui/qml_web.qrc
        )
        target_link_libraries(VisualRegressionTests PRIVATE owzx_app_core
            owzx_qml
            Qt6::Qml Qt6::Quick Qt6::QuickControls2 Qt6::OpenGL Qt6::Concurrent
            Qt6::Network Qt6::Test
        )
        # Same shared-SHA1 duplicate definitions as OWzxSlicer/QmlSmokeTests.
        if(MSVC)
            target_link_options(VisualRegressionTests PRIVATE /FORCE:MULTIPLE)
        else()
            target_link_options(VisualRegressionTests PRIVATE ${OWZX_ALLOW_MULTIDEF})
        endif()
        target_compile_definitions(VisualRegressionTests PRIVATE
            # QPA plugin discovery beside the deployed build/ Qt6Core.dll
            # (same mechanism as QmlSmokeTests above).
            OWZX_QT_PLATFORM_PLUGIN_DIR="${_qt6_platform_plugin_dir}"
            # Locates the committed tests/visual_baseline/ tree at runtime.
            QT_TESTCASE_SOURCEDIR="${CMAKE_SOURCE_DIR}"
        )
        add_test(NAME VisualRegressionTests COMMAND VisualRegressionTests)
        set_tests_properties(VisualRegressionTests PROPERTIES
            ENVIRONMENT "PATH=${_qt6_bin_dir}${_owzx_path_sep}${_owzx_inherited_path}"
            TIMEOUT 600
        )
    endif()

    qt_add_executable(PrepareSceneDataTests
        tests/PrepareSceneDataTests.cpp
        src/core/rendering/PrepareSceneData.cpp
        src/core/rendering/PrepareSceneData.h
        src/core/rendering/MeshBufferPool.cpp
        src/core/rendering/MeshBufferPool.h
        # Batch 4B: the chunk factory runs the crease-aware normal generator.
        src/core/rendering/SmoothNormals.cpp
        src/core/rendering/SmoothNormals.h
        src/core/rendering/BedSurfaceLayout.cpp
        src/core/rendering/BedSurfaceLayout.h
        src/core/rendering/MeshLodBuilder.cpp
        src/core/rendering/MeshLodBuilder.h
        src/core/services/PreviewExtruderColor.cpp
        src/core/rendering/SceneRenderStore.cpp
        src/core/rendering/SceneRenderStore.h
        # PICK-BVH: PrepareSceneData.cpp references the lazy raycaster.
        src/core/rendering/PickingRaycaster.cpp
        src/core/rendering/PickingRaycaster.h
        src/core/rendering/PickingPrimitives.h
        src/core/rendering/ViewportContextHit.h
        # B5-B: the preview-surface extraction + payload (Qt-POD only -- no
        # engine headers, keeping this target link-engine-free).
        src/core/rendering/TexturePreviewExtract.cpp
        src/core/rendering/TexturePreviewRenderData.cpp
        src/core/rendering/TexturePreviewRenderData.h
    )
    target_include_directories(PrepareSceneDataTests PRIVATE src)
    # O3: PrepareSceneData.cpp calls meshopt_optimizeVertexCache.
    target_include_directories(PrepareSceneDataTests PRIVATE
        "${CMAKE_SOURCE_DIR}/vendor/meshoptimizer")
    target_link_libraries(PrepareSceneDataTests PRIVATE Qt6::Test Qt6::Core Qt6::Gui owzx_meshopt TBB::tbb)
    add_test(NAME PrepareSceneDataTests COMMAND PrepareSceneDataTests)
    set_tests_properties(PrepareSceneDataTests PROPERTIES
        ENVIRONMENT "PATH=${_qt6_bin_dir}${_owzx_path_sep}${_owzx_inherited_path}"
    )

    # Phase 65: pure-math gizmo pick/drag library unit tests (GMATH-01/02/03).
    # GizmoMath has zero render deps (no QtOpenGL / QRhi) — only QtGui for
    # QVector3D / QVector4D / QMatrix4x4 — so the test target compiles
    # GizmoMath.cpp directly (like PrepareSceneDataTests) rather than linking
    # owzx_app_core. Keeps the test fast and isolated from the renderer.
    # AUTOMOC note: single-file QtTest with cpp-internal Q_OBJECT has weak moc
    # tracking (see tests/ViewModelSmokeTests.cpp:1-10); the canonical verify
    # script re-runs cmake configure after slot edits, for incremental builds
    # delete build/GizmoMathTests_autogen/timestamp.
    qt_add_executable(GizmoMathTests
        tests/GizmoMathTests.cpp
        src/core/rendering/GizmoMath.cpp
        src/core/rendering/GizmoMath.h
        # X3: the pick functions consume the same drawn-body vertex tables the
        # renderer uploads (pick == render), so the GizmoGeometry builders
        # must link into this target too.
        src/core/rendering/GizmoGeometry.cpp
        src/core/rendering/GizmoGeometry.h
    )
    target_include_directories(GizmoMathTests PRIVATE src)
    target_link_libraries(GizmoMathTests PRIVATE Qt6::Test Qt6::Core Qt6::Gui)
    add_test(NAME GizmoMathTests COMMAND GizmoMathTests)
    set_tests_properties(GizmoMathTests PROPERTIES
        ENVIRONMENT "PATH=${_qt6_bin_dir}${_owzx_path_sep}${_owzx_inherited_path}"
    )

    # X3: faithful upstream FlushVolCalc + FlushVolPredictor port (embedded
    # datasets, data-driven prediction, x1.3 dark->light correction, 20000
    # clamp). Standalone header-only target, no renderer deps.
    qt_add_executable(FlushVolCalculatorTests
        tests/FlushVolCalculatorTests.cpp
        src/core/FlushVolCalculator.h
    )
    target_include_directories(FlushVolCalculatorTests PRIVATE src)
    target_link_libraries(FlushVolCalculatorTests PRIVATE Qt6::Test Qt6::Core)
    add_test(NAME FlushVolCalculatorTests COMMAND FlushVolCalculatorTests)
    set_tests_properties(FlushVolCalculatorTests PROPERTIES
        ENVIRONMENT "PATH=${_qt6_bin_dir}${_owzx_path_sep}${_owzx_inherited_path}"
    )

    qt_add_executable(SlicePreflightTests
        tests/SlicePreflightTests.cpp
        src/core/services/doctor/SlicePreflight.cpp
        src/core/services/doctor/SlicePreflight.h
    )
    target_include_directories(SlicePreflightTests PRIVATE src)
    target_link_libraries(SlicePreflightTests PRIVATE Qt6::Test Qt6::Core)
    add_test(NAME SlicePreflightTests COMMAND SlicePreflightTests)
    set_tests_properties(SlicePreflightTests PROPERTIES
        ENVIRONMENT "PATH=${_qt6_bin_dir}${_owzx_path_sep}${_owzx_inherited_path}"
    )

    qt_add_executable(GCodeProcessAuditTests
        tests/GCodeProcessAuditTests.cpp
        src/core/services/doctor/GCodeProcessAudit.cpp
        src/core/services/doctor/GCodeProcessAudit.h
    )
    target_include_directories(GCodeProcessAuditTests PRIVATE src)
    target_link_libraries(GCodeProcessAuditTests PRIVATE Qt6::Test Qt6::Core)
    add_test(NAME GCodeProcessAuditTests COMMAND GCodeProcessAuditTests)
    set_tests_properties(GCodeProcessAuditTests PROPERTIES
        ENVIRONMENT "PATH=${_qt6_bin_dir}${_owzx_path_sep}${_owzx_inherited_path}"
    )

    # Release selection and actual network requests against a loopback feed.
    qt_add_executable(UpdateCheckServiceTests
        tests/UpdateCheckServiceTests.cpp
        src/core/services/UpdateCheckService.cpp
        src/core/services/UpdateCheckService.h
    )
    # The service compiles against the generated libslic3r_version.h
    # (SoftFever_VERSION); configure generates the header before targets
    # build, so the test target resolves it the same way as app core.
    target_include_directories(UpdateCheckServiceTests PRIVATE src
        "${CMAKE_BINARY_DIR}/libslic3r_generated")
    target_link_libraries(UpdateCheckServiceTests PRIVATE Qt6::Test Qt6::Core Qt6::Network)
    add_test(NAME UpdateCheckServiceTests COMMAND UpdateCheckServiceTests)
    set_tests_properties(UpdateCheckServiceTests PROPERTIES
        ENVIRONMENT "PATH=${_qt6_bin_dir}${_owzx_path_sep}${_owzx_inherited_path}"
    )

    # v5.16 (NAVIGATOR): 3D navigator cube math tests (hit-test grid, snap
    # directions, drag clamp, orientation mapping -- the ImGuizmo
    # ViewManipulate port). Standalone, no live renderer.
    qt_add_executable(NavigatorCubeTests
        tests/NavigatorCubeTests.cpp
        src/core/rendering/NavigatorCube.cpp
        src/core/rendering/NavigatorCube.h
    )
    target_include_directories(NavigatorCubeTests PRIVATE src)
    target_link_libraries(NavigatorCubeTests PRIVATE Qt6::Test Qt6::Core Qt6::Gui)
    add_test(NAME NavigatorCubeTests COMMAND NavigatorCubeTests)
    set_tests_properties(NavigatorCubeTests PROPERTIES
        ENVIRONMENT "PATH=${_qt6_bin_dir}${_owzx_path_sep}${_owzx_inherited_path}"
    )

    # P14 (CAM-PARITY): upstream camera behavior lock (quaternion
    # orientation, +-90 zenit clamp, free trackball, orbit pivot, pick pan,
    # zoom bounds, target validation). Standalone, no live renderer.
    qt_add_executable(CameraParityTests
        tests/CameraParityTests.cpp
        src/qml_gui/Renderer/CameraController.cpp
        src/qml_gui/Renderer/CameraController.h
    )
    target_include_directories(CameraParityTests PRIVATE src)
    target_link_libraries(CameraParityTests PRIVATE Qt6::Test Qt6::Core Qt6::Gui)
    add_test(NAME CameraParityTests COMMAND CameraParityTests)
    set_tests_properties(CameraParityTests PROPERTIES
        ENVIRONMENT "PATH=${_qt6_bin_dir}${_owzx_path_sep}${_owzx_inherited_path}"
    )

    # Phase 72: precise object picking tests. Standalone target that exercises
    # the source-truth screen ray -> ray-AABB -> Moller triangle path without a
    # live QRhi/OpenGL renderer.
    qt_add_executable(ObjectPickingTests
        tests/ObjectPickingTests.cpp
        src/core/rendering/ObjectPicking.cpp
        src/core/rendering/ObjectPicking.h
        src/core/rendering/PickingRaycaster.cpp
        src/core/rendering/PickingRaycaster.h
        src/core/rendering/PickingPrimitives.h
        src/core/rendering/GizmoMath.cpp
        src/core/rendering/GizmoMath.h
        # X3: GizmoMath grabber picking consumes the GizmoGeometry drawn-body
        # vertex tables (pick == render).
        src/core/rendering/GizmoGeometry.cpp
        src/core/rendering/GizmoGeometry.h
        src/core/rendering/PrepareSceneData.cpp
        src/core/rendering/PrepareSceneData.h
        src/core/rendering/MeshBufferPool.cpp
        src/core/rendering/MeshBufferPool.h
        src/core/rendering/SmoothNormals.cpp
        src/core/rendering/SmoothNormals.h
        src/core/rendering/MeshLodBuilder.cpp
        src/core/rendering/MeshLodBuilder.h
        src/core/services/PreviewExtruderColor.cpp
        src/core/rendering/SceneRenderStore.cpp
        src/core/rendering/SceneRenderStore.h
        src/core/rendering/ViewportContextHit.h
    )
    target_include_directories(ObjectPickingTests PRIVATE src
        "${CMAKE_SOURCE_DIR}/vendor/meshoptimizer")
    target_link_libraries(ObjectPickingTests PRIVATE Qt6::Test Qt6::Core Qt6::Gui owzx_meshopt TBB::tbb)

    add_test(NAME ObjectPickingTests COMMAND ObjectPickingTests)
    set_tests_properties(ObjectPickingTests PROPERTIES
        ENVIRONMENT "PATH=${_qt6_bin_dir}${_owzx_path_sep}${_owzx_inherited_path}"
    )

    qt_add_executable(ViewportContextMenuTests tests/ViewportContextMenuTests.cpp
        src/qml_gui/qml_assets.qrc
    )
    target_link_libraries(ViewportContextMenuTests PRIVATE owzx_app_core
        Qt6::Qml Qt6::Quick Qt6::QuickControls2 Qt6::OpenGL Qt6::Test
    )
    if(MSVC)
        target_link_options(ViewportContextMenuTests PRIVATE /FORCE:MULTIPLE)
    else()
        target_link_options(ViewportContextMenuTests PRIVATE ${OWZX_ALLOW_MULTIDEF})
    endif()
    add_test(NAME ViewportContextMenuTests COMMAND ViewportContextMenuTests)
    set_tests_properties(ViewportContextMenuTests PROPERTIES
        ENVIRONMENT "PATH=${_qt6_bin_dir}${_owzx_path_sep}${_owzx_inherited_path}"
    )

    # Phase 66: gizmo geometry builder snapshot tests (GGEO-01/02/03). Pins
    # vertex counts (move=114, rotate=5184, scale=114), per-axis colors, and
    # bounding ranges so Phase 68 RHI rendering can rely on the layout.
    # Standalone pattern (compiles GizmoGeometry.cpp directly, like
    # GizmoMathTests/PrepareSceneDataTests). AUTOMOC note: same weak-moc
    # caveat as GizmoMathTests; canonical verify reconfigures, for incremental
    # builds delete build/GizmoGeometryTests_autogen/timestamp.
    qt_add_executable(GizmoGeometryTests
        tests/GizmoGeometryTests.cpp
        src/core/rendering/GizmoGeometry.cpp
        src/core/rendering/GizmoGeometry.h
        # 5.2 batch B1: the cut-plane frame helper is header-only
        # (CutPlaneFrame.h); the drag-contract test drives the real
        # GizmoMath::rayToAxisT, so GizmoMath.cpp links here too.
        src/core/rendering/GizmoMath.cpp
        src/core/rendering/GizmoMath.h
    )
    target_include_directories(GizmoGeometryTests PRIVATE src)
    target_link_libraries(GizmoGeometryTests PRIVATE Qt6::Test Qt6::Core Qt6::Gui)
    add_test(NAME GizmoGeometryTests COMMAND GizmoGeometryTests)
    set_tests_properties(GizmoGeometryTests PROPERTIES
        ENVIRONMENT "PATH=${_qt6_bin_dir}${_owzx_path_sep}${_owzx_inherited_path}"
    )

    # Batch 3A (Core 3D Preview): pure toolpath geometry lock. Stadium bead
    # template topology/normals + z grounding, layer -> instanced draw-range
    # table, GPU line/marker instance building, PreviewBlock UBO packing and
    # the ghost-shell raft offset through the preview package. Links
    # owzx_app_core (PreviewStyle constants live in PreviewRenderPackage.cpp;
    # same pattern as ViewModelSmokeTests). AUTOMOC note: same weak-moc caveat
    # as ViewModelSmokeTests -- the canonical verify re-runs cmake configure
    # after slot edits; for incremental builds delete
    # build/PreviewToolpathGeometryTests_autogen/timestamp.
    qt_add_executable(PreviewToolpathGeometryTests tests/PreviewToolpathGeometryTests.cpp)
    target_link_libraries(PreviewToolpathGeometryTests PRIVATE owzx_app_core owzx_viewport_shaders
        Qt6::Qml Qt6::Quick Qt6::QuickControls2 Qt6::OpenGL Qt6::Concurrent Qt6::Network Qt6::Test
    )
    if(MSVC)
        target_link_options(PreviewToolpathGeometryTests PRIVATE /FORCE:MULTIPLE)
    else()
        target_link_options(PreviewToolpathGeometryTests PRIVATE ${OWZX_ALLOW_MULTIDEF})
    endif()
    add_test(NAME PreviewToolpathGeometryTests COMMAND PreviewToolpathGeometryTests)
    set_tests_properties(PreviewToolpathGeometryTests PROPERTIES
        ENVIRONMENT "PATH=${_qt6_bin_dir}${_owzx_path_sep}${_owzx_inherited_path}"
    )

    # PartPlate geometry + multi-plate arrangement tests (v3.2 Phase 29).
    # Links owzx_app_core (same pattern as ViewModelSmokeTests) so PartPlate/
    # PartPlateList sources + libslic3r (HAS_LIBSLIC3R) are available.
    # AUTOMOC note: same weak-moc caveat as ViewModelSmokeTests — the canonical
    # verify script re-runs cmake configure after slot edits; for incremental
    # builds, delete build/PartPlateTests_autogen/timestamp.
    qt_add_executable(PartPlateTests tests/PartPlateTests.cpp
        src/qml_gui/qml_assets.qrc
    )
    target_link_libraries(PartPlateTests PRIVATE owzx_app_core
        Qt6::Qml Qt6::Quick Qt6::QuickControls2 Qt6::OpenGL Qt6::Concurrent Qt6::Network Qt6::Test
    )
    target_compile_definitions(PartPlateTests PRIVATE
        QT_TESTCASE_SOURCEDIR="${CMAKE_SOURCE_DIR}"
    )
    if(MSVC)
        target_link_options(PartPlateTests PRIVATE /FORCE:MULTIPLE /SUBSYSTEM:CONSOLE)
    else()
        target_link_options(PartPlateTests PRIVATE ${OWZX_ALLOW_MULTIDEF})
    endif()
    add_test(NAME PartPlateTests COMMAND PartPlateTests)
    set_tests_properties(PartPlateTests PROPERTIES
        ENVIRONMENT "PATH=${_qt6_bin_dir}${_owzx_path_sep}${_owzx_inherited_path}"
    )

    qt_add_executable(EditHistoryIntegrityTests tests/EditHistoryIntegrityTests.cpp)
    target_link_libraries(EditHistoryIntegrityTests PRIVATE owzx_app_core
        Qt6::Qml Qt6::Quick Qt6::QuickControls2 Qt6::OpenGL Qt6::Concurrent Qt6::Network Qt6::Test
    )
    if(MSVC)
        target_link_options(EditHistoryIntegrityTests PRIVATE /FORCE:MULTIPLE /SUBSYSTEM:CONSOLE)
    else()
        target_link_options(EditHistoryIntegrityTests PRIVATE ${OWZX_ALLOW_MULTIDEF})
    endif()
    add_test(NAME EditHistoryIntegrityTests COMMAND EditHistoryIntegrityTests)
    set_tests_properties(EditHistoryIntegrityTests PROPERTIES
        ENVIRONMENT "PATH=${_qt6_bin_dir}${_owzx_path_sep}${_owzx_inherited_path}"
    )

    # S5 (audit 2026-10-10 ch.4): permanent behavior locks for the first
    # m_mockVolumes mirror-retirement cut — changeVolumeType must work on
    # file-imported (mirror-less) objects, and the converged
    # syncObjectMetadataMirrors() must keep the metadata mirrors consistent
    # across the structural object operations. Links owzx_app_core (same
    # pattern as PartPlateTests) so the real service + libslic3r
    # (HAS_LIBSLIC3R) are available.
    # AUTOMOC note: same weak-moc caveat as PartPlateTests — for incremental
    # builds delete build/ProjectMirrorTests_autogen/timestamp.
    qt_add_executable(ProjectMirrorTests tests/ProjectMirrorTests.cpp)
    target_link_libraries(ProjectMirrorTests PRIVATE owzx_app_core
        Qt6::Qml Qt6::Quick Qt6::QuickControls2 Qt6::OpenGL Qt6::Concurrent Qt6::Network Qt6::Test
    )
    target_compile_definitions(ProjectMirrorTests PRIVATE
        QT_TESTCASE_SOURCEDIR="${CMAKE_SOURCE_DIR}"
    )
    if(MSVC)
        target_link_options(ProjectMirrorTests PRIVATE /FORCE:MULTIPLE /SUBSYSTEM:CONSOLE)
    else()
        target_link_options(ProjectMirrorTests PRIVATE ${OWZX_ALLOW_MULTIDEF})
    endif()
    add_test(NAME ProjectMirrorTests COMMAND ProjectMirrorTests)
    set_tests_properties(ProjectMirrorTests PROPERTIES
        ENVIRONMENT "PATH=${_qt6_bin_dir}${_owzx_path_sep}${_owzx_inherited_path}"
    )

    # Phase 67: gizmo state wiring tests (GWIRE-02). Verifies the free
    # GizmoCenter::fromSelectedBatch helper that derives the gizmo center from
    # the selected object's AABB midpoint. Standalone pattern (compiles
    # GizmoCenter.cpp + PrepareSceneData.cpp directly, like GizmoMathTests) -
    # no owzx_app_core / QRhi / libslic3r dependency.
    # AUTOMOC note: same weak-moc caveat; canonical verify reconfigures, for
    # incremental builds delete build/GizmoStateWiringTests_autogen/timestamp.
    qt_add_executable(GizmoStateWiringTests
        tests/GizmoStateWiringTests.cpp
        src/core/rendering/GizmoCenter.cpp
        src/core/rendering/GizmoCenter.h
        src/core/rendering/PrepareSceneData.cpp
        src/core/rendering/PrepareSceneData.h
        src/core/rendering/MeshBufferPool.cpp
        src/core/rendering/MeshBufferPool.h
        src/core/rendering/SmoothNormals.cpp
        src/core/rendering/SmoothNormals.h
        src/core/rendering/MeshLodBuilder.cpp
        src/core/rendering/MeshLodBuilder.h
        src/core/services/PreviewExtruderColor.cpp
        src/core/rendering/SceneRenderStore.cpp
        src/core/rendering/SceneRenderStore.h
        # PICK-BVH: PrepareSceneData.cpp references the lazy raycaster (same
        # pattern as PrepareSceneDataTests above).
        src/core/rendering/PickingRaycaster.cpp
        src/core/rendering/PickingRaycaster.h
        src/core/rendering/PickingPrimitives.h
        src/core/rendering/ViewportContextHit.h
    )
    target_include_directories(GizmoStateWiringTests PRIVATE src
        "${CMAKE_SOURCE_DIR}/vendor/meshoptimizer")
    target_link_libraries(GizmoStateWiringTests PRIVATE Qt6::Test Qt6::Core Qt6::Gui owzx_meshopt TBB::tbb)
    add_test(NAME GizmoStateWiringTests COMMAND GizmoStateWiringTests)
    set_tests_properties(GizmoStateWiringTests PROPERTIES
        ENVIRONMENT "PATH=${_qt6_bin_dir}${_owzx_path_sep}${_owzx_inherited_path}"
    )

    # Phase 55-01 Wave 0: ;TYPE: parser / view-mode scaffold for Plan 02.
    # Links owzx_app_core + Qt modules (same pattern as ViewModelSmokeTests)
    # so the real PreviewViewModel and its loadGCodeForPreview path are
    # available. Plan 01 only registers the target + RED scaffold; Plan 02
    # implements the 20-role fine-grained parser, the 17-mode list, and the
    # Summary legend sentinel that flip the QEXPECT_FAIL / QSKIP slots green.
    # AUTOMOC caveat: same weak-moc dependency as ViewModelSmokeTests /
    # PartPlateTests -- the canonical verify script re-runs cmake configure
    # after slot edits; for incremental builds, delete
    #   build/PreviewParserTests_autogen/timestamp
    qt_add_executable(PreviewParserTests tests/PreviewParserTests.cpp)
    target_link_libraries(PreviewParserTests PRIVATE owzx_app_core
        Qt6::Qml Qt6::Quick Qt6::QuickControls2 Qt6::OpenGL Qt6::Concurrent Qt6::Network Qt6::Test
    )
    target_compile_definitions(PreviewParserTests PRIVATE
        QT_TESTCASE_SOURCEDIR="${CMAKE_SOURCE_DIR}"
    )
    if(MSVC)
        target_link_options(PreviewParserTests PRIVATE /FORCE:MULTIPLE)
    else()
        target_link_options(PreviewParserTests PRIVATE ${OWZX_ALLOW_MULTIDEF})
    endif()
    add_test(NAME PreviewParserTests COMMAND PreviewParserTests)
    set_tests_properties(PreviewParserTests PROPERTIES
        ENVIRONMENT "PATH=${_qt6_bin_dir}${_owzx_path_sep}${_owzx_inherited_path}"
    )

    # PerfBench (PERF): stage-level headless benchmark of the real pipeline
    # (ProjectService -> meshData -> PrepareSceneData -> ObjectPicking,
    # SliceService, PreviewViewModel gcode parse). Deliberately NOT part of
    # the pass/fail verify gate: run it via scripts/perf/run_stage_bench.ps1
    # and record results in docs/perf-baseline.md (standing rule: re-run the
    # efficiency self-test after perf-relevant changes; no regression).
    # Same link surface as PreviewParserTests; same AUTOMOC weak-moc caveat
    # (the canonical verify reconfigures).
    qt_add_executable(PerfBench tests/PerfBench.cpp)
    target_link_libraries(PerfBench PRIVATE owzx_app_core
        Qt6::Qml Qt6::Quick Qt6::QuickControls2 Qt6::OpenGL Qt6::Concurrent Qt6::Network Qt6::Test
    )
    if(MSVC)
        target_link_options(PerfBench PRIVATE /FORCE:MULTIPLE)
    else()
        target_link_options(PerfBench PRIVATE ${OWZX_ALLOW_MULTIDEF})
    endif()

endif()

if(BUILD_TESTING)
    # Patch-state detection regression (script mode, no build products):
    # recomputes the series fingerprint + submodule diff hash and compares
    # them against the configure stamp, in both directions.
    add_test(
        NAME PatchStateCheck
        COMMAND ${CMAKE_COMMAND}
            -DOWZX_SRC=${CMAKE_SOURCE_DIR}
            -DOWZX_BUILD=${CMAKE_BINARY_DIR}
            -P ${CMAKE_SOURCE_DIR}/tests/PatchStateCheck.cmake
    )
    set_tests_properties(PatchStateCheck PROPERTIES TIMEOUT 300)
    find_package(Python3 COMPONENTS Interpreter QUIET)
    if(Python3_Interpreter_FOUND)
        add_test(
            NAME ParamRegressionComparatorTests
            COMMAND ${Python3_EXECUTABLE} -B -m unittest
                tests.param_regression.test_gcode_compare
                tests.param_regression.test_param_regression_runner
                -v
            WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
        )
        add_test(
            NAME CadSandboxTests
            COMMAND ${Python3_EXECUTABLE} -B -m unittest
                tests.cad.test_build123d_sandbox
                -v
            WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
        )
        add_test(
            NAME ThreejsSandboxTests
            COMMAND ${Python3_EXECUTABLE} -B -m unittest
                tests.cad.test_threejs_sandbox
                -v
            WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
        )
    endif()
endif()

# ── CLI ────────────────────────────────────────────────────────────────────
if(OWZX_RENDER_BENCH)
    find_package(Qt6 REQUIRED COMPONENTS Core Gui GuiPrivate ShaderTools)

    qt_add_executable(owzx-render-bench
        tools/render_bench/main.cpp
    )
    target_include_directories(owzx-render-bench PRIVATE
        tools/render_bench
    )
    set_target_properties(owzx-render-bench PROPERTIES WIN32_EXECUTABLE FALSE)
    target_link_libraries(owzx-render-bench PRIVATE
        Qt6::Core
        Qt6::Gui
        Qt6::GuiPrivate
    )
    qt_add_shaders(owzx-render-bench "render_bench_shaders"
        PREFIX
            "/render_bench/shaders"
        BASE
            "tools/render_bench/shaders"
        FILES
            tools/render_bench/shaders/segment.vert
            tools/render_bench/shaders/segment.frag
    )
endif()

if(BUILD_CLI AND BUILD_LIBSLIC3R AND TARGET libslic3r)
    add_library(owzx_cli_core OBJECT
        src/nanosvg_impl.cpp
        src/core/model/PartPlate.cpp
        src/core/model/PartPlate.h
        src/core/model/PartPlateList.cpp
        src/core/model/PartPlateList.h
        src/core/rendering/PrepareSceneData.cpp
        src/core/rendering/PrepareSceneData.h
        src/core/rendering/PickingRaycaster.cpp
        src/core/rendering/PickingRaycaster.h
        src/core/rendering/PickingPrimitives.h
        src/core/rendering/MeshBufferPool.cpp
        src/core/rendering/MeshBufferPool.h
        src/core/rendering/SmoothNormals.cpp
        src/core/rendering/SmoothNormals.h
        src/core/rendering/MeshLodBuilder.cpp
        src/core/rendering/MeshLodBuilder.h
        src/core/services/PreviewExtruderColor.cpp
        src/core/rendering/SceneRenderStore.cpp
        src/core/rendering/SceneRenderStore.h
        src/core/util/RuntimeResources.cpp
        src/core/util/RuntimeResources.h
        src/core/services/ProjectService.cpp
        src/core/services/ProjectService.h
        src/core/services/project/ProjectServiceInternal.h
        src/core/services/project/ProjectServiceInternal.cpp
        src/core/services/DynamicEnumCandidates.cpp
        src/core/services/project/ProjectConfigStore.cpp
        src/core/services/project/ProjectInstanceTransforms.cpp
        src/core/services/project/PrimitiveGeometry.h
        src/core/services/project/PrimitiveGeometry.cpp
        src/core/services/project/ProjectModelStore.cpp
        src/core/services/project/ProjectPlateSlicing.cpp
        src/core/services/project/ProjectStateFingerprint.cpp
        src/core/services/project/ProjectSnapshotStore.cpp
        src/core/services/project/ProjectIOService.cpp
        src/core/services/project/ObjColorImport.cpp
        src/core/services/project/ObjColorImport.h
        src/core/services/project/ObjColorReader.cpp
        src/core/services/project/AssemblyTransform.h
        src/core/services/project/ObjectPlacement.cpp
        src/core/services/project/GroupedImport.cpp
        src/core/services/project/BinaryStlFastReader.h
        src/core/services/project/BinaryStlFastReader.cpp
        src/core/services/project/Project3mfSidecars.cpp
        src/core/services/project/Project3mfPersistence.cpp
        src/core/services/project/ProjectGcode3mfExport.cpp
        src/core/services/project/ArchiveTarget.h
        src/core/services/project/ProjectEmbossService.cpp
        src/core/services/project/MeshEditService.cpp
        src/core/services/project/MeshRepairTransaction.cpp
        src/core/services/project/MeshRepairTransaction.h
        # 5.2 batch B6: Cut by contour -- PartSelection port as a pure
        # libslic3r-backed unit (split classification + contour map + ray pick).
        src/core/services/project/CutContourSelection.h
        src/core/services/project/CutContourSelection.cpp
        # has_valid_groove geometry gate (upstream GLGizmoCut.cpp:874-899/
        # :3448-3472 as pure libslic3r math).
        src/core/services/project/CutGrooveProfile.h
        src/core/services/project/CutGrooveProfile.cpp
        src/core/services/project/PlateArchiveMembers.h
        src/core/services/project/PlateContents.h
        src/core/services/project/PlateContents.cpp
        src/core/services/project/HistoryIdentity.h
        src/core/services/project/VolumeRemoval.h
        src/core/services/project/VolumeRemoval.cpp
        src/core/services/project/PlateLayoutService.cpp
        src/core/services/project/PlateFillBedService.cpp
        src/core/services/project/BrimEarsService.cpp
        src/core/services/project/ArrangeCompute.cpp
        src/core/services/StepMeshPrompt.cpp
        src/core/services/MultipartPrompt.cpp
        src/core/services/StepMeshPrompt.h
        src/core/services/SliceService.cpp
        src/core/services/SliceService.h
        src/core/services/SliceDataCache.h
        src/core/services/PreviewRenderPackage.cpp
        src/core/services/PreviewRenderPackage.h
        src/core/services/SliceConfigBuilder.cpp
        src/core/services/SliceConfigBuilder.h
        src/core/services/MultiNozzleService.cpp
        src/core/services/MultiNozzleService.h
        src/core/services/BeltCalibration.cpp
        src/core/services/BeltCalibration.h
        src/core/services/CalibrationSliceOverlay.cpp
        src/core/services/CalibrationSliceOverlay.h
        src/core/services/FilamentLedger.h
        src/core/services/SliceArtifactExtractor.cpp
        src/core/services/SliceArtifactExtractor.h
        src/core/model/SliceOutputChecks.h
        src/core/services/ExportDestination.cpp
        src/core/services/ExportDestination.h
        src/core/services/GCodeExportService.cpp
        src/core/services/GCodeExportService.h
        src/core/services/GCodePostProcessor.cpp
        src/core/services/GCodePostProcessor.h
        src/core/services/PresetService.cpp
        src/core/services/PresetImport.h
        src/core/services/OrcaPresetReader.h
        src/core/services/OrcaPresetReader.cpp
        src/core/services/OrcaPresetLimits.h
        src/core/services/OrcaPresetWriter.h
        src/core/services/OrcaPresetWriter.cpp
        src/core/services/PresetService.h
        src/core/services/CadArchiveBindings.h
        src/core/services/CadArchiveBindings.cpp
        src/cli/CliRunner.cpp
        src/cli/CliSettings.cpp
        src/cli/CliRunner.h
    )
    target_include_directories(owzx_cli_core PUBLIC
        src
        ${OWZX_UPSTREAM_ROOT}/src
        "${CMAKE_SOURCE_DIR}/vendor/meshoptimizer"
    )
    target_compile_definitions(owzx_cli_core PUBLIC
        HAS_LIBSLIC3R=1
    )
    if(MSVC)
        target_compile_definitions(owzx_cli_core PRIVATE
            BOOST_ALL_NO_LIB
            BOOST_USE_WINAPI_VERSION=0x602
            BOOST_SYSTEM_USE_UTF8
        )
    endif()
    target_link_libraries(owzx_cli_core PUBLIC
        Qt6::Core Qt6::Gui Qt6::Concurrent libslic3r owzx_meshopt
    )

    add_executable(owzx-cli src/cli/main_cli.cpp)
    target_link_libraries(owzx-cli PRIVATE owzx_cli_core)
    add_dependencies(owzx-cli owzx_engine_metadata)
    # Console app — NOT WIN32_EXECUTABLE

    # Diagnostic binary for the paired CLI benchmark. The alternative
    # translation unit precedes the static engine archive so only that
    # archive member is omitted. No generated code enters either product.
    option(OWZX_SEAM_REFERENCE_CLI "Build a diagnostic CLI with pinned seam placement and ray traversal" OFF)
    if(OWZX_SEAM_REFERENCE_CLI)
        if(NOT TARGET libslic3r_from_source)
            message(FATAL_ERROR "Seam comparison requires the source engine")
        endif()
        set(seam_source "src/libslic3r/GCode/SeamPlacer.cpp")
        execute_process(
            COMMAND "${OWZX_GIT_EXECUTABLE}" -C "${OWZX_UPSTREAM_ROOT}" show "HEAD:${seam_source}"
            OUTPUT_VARIABLE seam_reference RESULT_VARIABLE seam_status
        )
        if(NOT seam_status EQUAL 0 OR NOT seam_reference)
            message(FATAL_ERROR "Could not read the unpatched ${seam_source}")
        endif()
        # Patch 0022 also changes template traversal in AABBTreeIndirect.
        # Give the pinned templates a separate namespace and include guard so
        # link-time instantiation folding cannot select the production code.
        execute_process(
            COMMAND "${OWZX_GIT_EXECUTABLE}" -C "${OWZX_UPSTREAM_ROOT}" show "HEAD:src/libslic3r/AABBTreeIndirect.hpp"
            OUTPUT_VARIABLE tree_reference RESULT_VARIABLE tree_status
        )
        if(NOT tree_status EQUAL 0 OR NOT tree_reference)
            message(FATAL_ERROR "Could not read the pinned AABBTreeIndirect.hpp")
        endif()
        string(REPLACE "AABBTreeIndirect" "SeamReferenceTree" tree_reference "${tree_reference}")
        string(REPLACE "libslic3r/AABBTreeIndirect.hpp" "SeamReferenceTree.hpp" seam_reference "${seam_reference}")
        # Only the visibility rays use this isolated tree. The contour
        # trees are populated by AABBTreeLines and must keep its type.
        foreach(ray_site IN ITEMS
                "AABBTreeIndirect::Tree<3, float> &raycasting_tree"
                "raycasting_tree = AABBTreeIndirect::build_aabb_tree_over_indexed_triangle_set"
                "AABBTreeIndirect::intersect_ray_first_hit"
                "AABBTreeIndirect::intersect_ray_all_hits")
            string(FIND "${seam_reference}" "${ray_site}" ray_offset)
            if(ray_offset EQUAL -1)
                message(FATAL_ERROR "Pinned seam ray site changed: ${ray_site}")
            endif()
            string(REPLACE "AABBTreeIndirect::" "SeamReferenceTree::" reference_site "${ray_site}")
            string(REPLACE "${ray_site}" "${reference_site}" seam_reference "${seam_reference}")
        endforeach()
        file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/SeamReferenceTree.hpp" CONTENT "${tree_reference}")
        unset(tree_reference)
        set(reference_file "${CMAKE_CURRENT_BINARY_DIR}/SeamPlacerReference.cpp")
        file(GENERATE OUTPUT "${reference_file}" CONTENT "${seam_reference}")
        unset(seam_reference)
        add_library(owzx_seam_reference OBJECT "${reference_file}")
        set_target_properties(owzx_seam_reference PROPERTIES
            AUTOMOC OFF AUTOUIC OFF
            INCLUDE_DIRECTORIES "$<TARGET_PROPERTY:libslic3r_from_source,INCLUDE_DIRECTORIES>;${OWZX_UPSTREAM_ROOT}/src/libslic3r/GCode"
            COMPILE_DEFINITIONS "$<TARGET_PROPERTY:libslic3r_from_source,COMPILE_DEFINITIONS>"
            COMPILE_OPTIONS "$<TARGET_PROPERTY:libslic3r_from_source,COMPILE_OPTIONS>")
        add_executable(owzx-cli-seam-reference src/cli/main_cli.cpp $<TARGET_OBJECTS:owzx_seam_reference>)
        target_link_libraries(owzx-cli-seam-reference PRIVATE owzx_cli_core)
        add_dependencies(owzx-cli-seam-reference owzx_engine_metadata)
    endif()

    if(BUILD_TESTING)
        find_package(Qt6 REQUIRED COMPONENTS Test)
        qt_add_executable(CliTests tests/CliTests.cpp)
        target_link_libraries(CliTests PRIVATE Qt6::Test miniz_from_source)
        target_compile_definitions(CliTests PRIVATE
            QT_TESTCASE_SOURCEDIR="${CMAKE_SOURCE_DIR}"
        )
        if(TARGET CadEditPersistenceTests)
            add_dependencies(CadEditPersistenceTests owzx-cli)
            target_compile_definitions(CadEditPersistenceTests PRIVATE
                OWZX_CAD_TEST_CLI="$<TARGET_FILE:owzx-cli>")
        endif()
        add_dependencies(CliTests owzx-cli)
        if(TARGET SliceExportSafetyTests)
            add_dependencies(SliceExportSafetyTests owzx-cli)
            target_compile_definitions(SliceExportSafetyTests PRIVATE OWZX_TEST_CLI)
        endif()
        add_test(NAME CliTests COMMAND CliTests)
        set_tests_properties(CliTests PROPERTIES
            ENVIRONMENT "PATH=${_qt6_bin_dir}${_owzx_path_sep}${_owzx_inherited_path}"
            TIMEOUT 300
        )
    endif()
endif()

# Qt's executable finalizer scans the entire source directory per target to
# discover static QML plugins. With shared Qt, our NO_PLUGIN module
# is linked directly and tests load Qt plugins dynamically. Keep the app's
# import scan for deployment and leave static Qt configurations untouched.
if((APPLE OR WIN32) AND BUILD_TESTING)
    get_target_property(_owzx_qml_type Qt6::Qml TYPE)
    if(_owzx_qml_type STREQUAL "SHARED_LIBRARY")
        get_property(_owzx_tests DIRECTORY PROPERTY TESTS)
        foreach(_test IN LISTS _owzx_tests ITEMS PerfBench)
            if(TARGET "${_test}")
                set_property(TARGET "${_test}" PROPERTY QT_QML_MODULE_NO_IMPORT_SCAN TRUE)
            endif()
        endforeach()
    endif()
endif()

# I2 -- i18n 翻译文件
set(owzx_translation_targets OWzxSlicer)
if(TARGET E2EWorkflowTests)
    list(APPEND owzx_translation_targets E2EWorkflowTests)
endif()
if(TARGET QmlInteractiveUiTests)
    list(APPEND owzx_translation_targets QmlInteractiveUiTests)
endif()
qt_add_translations(TARGETS ${owzx_translation_targets}
    TS_FILES
        i18n/zh_CN.ts
        i18n/en.ts
        i18n/ja.ts
        i18n/ko.ts
        i18n/de.ts
        i18n/fr.ts
)

# Load upstream option labels separately from application translations.
# The PO files have an empty Qt context and must never override UI strings.
set(_option_catalog_dir "${CMAKE_CURRENT_BINARY_DIR}/option_i18n")
set(_option_catalogs)
foreach(_lang IN ITEMS de fr ja ko)
    set(_po "${OWZX_UPSTREAM_ROOT}/localization/i18n/${_lang}/OrcaSlicer_${_lang}.po")
    set(_qm "${_option_catalog_dir}/${_lang}.qm")
    add_custom_command(OUTPUT "${_qm}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${_option_catalog_dir}"
        COMMAND Qt6::lconvert -i "${_po}" -o "${_qm}"
        DEPENDS "${_po}" Qt6::lconvert
        VERBATIM)
    list(APPEND _option_catalogs "${_qm}")
endforeach()
foreach(_target IN LISTS owzx_translation_targets)
    qt_add_resources(${_target} "option_catalogs_${_target}"
        PREFIX "/option_i18n" BASE "${_option_catalog_dir}" FILES ${_option_catalogs})
endforeach()
