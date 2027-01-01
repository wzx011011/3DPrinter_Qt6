# ==============================================================================
# BuildLibslic3rFromSource.cmake - Compile libslic3r from upstream source
#
# This cmake file compiles libslic3r from source instead of importing the
# pre-built library. It mirrors the upstream CMakeLists.txt from:
#   third_party/OrcaSlicer/src/libslic3r/CMakeLists.txt
#
# Strategy:
#   - Glob all .cpp and .hpp files from the libslic3r directory
#   - Set up the same include paths, definitions, and dependencies
#   - Create STATIC library targets: libslic3r_from_source, libslic3r_cgal_from_source
#   - Generate libslic3r_version.h from the template
#   - Handle PCH via pchheader.hpp
#   - Resolve OCCT using the dependency installation for the selected platform
#   - Export an INTERFACE target `libslic3r` for consumers to link against
#
# Note: This is a drop-in replacement for BuildLibslic3r.cmake
# ==============================================================================

message(STATUS "=== BuildLibslic3rFromSource: Compiling libslic3r from source ===")

# ─── Path definitions ────────────────────────────────────────────────────────
if(NOT DEFINED OWZX_UPSTREAM_ROOT)
    set(OWZX_UPSTREAM_ROOT "${CMAKE_SOURCE_DIR}/third_party/OrcaSlicer" CACHE PATH "Upstream OrcaSlicer source checkout")
endif()
set(UPSTREAM_ROOT    "${OWZX_UPSTREAM_ROOT}")
set(LIBSLIC3R_SRC_DIR "${UPSTREAM_ROOT}/src/libslic3r")
set(UPSTREAM_SRC     "${UPSTREAM_ROOT}/src")
set(UPSTREAM_DEPS    "${UPSTREAM_ROOT}/deps_src")
set(LIBSLIC3R_GEN_DIR "${CMAKE_CURRENT_BINARY_DIR}/libslic3r_generated")
set(LIBSLIC3R_RELATIVE_GEN_DIR "${CMAKE_CURRENT_BINARY_DIR}/libslic3r")

# Create generated header directory
file(MAKE_DIRECTORY "${LIBSLIC3R_GEN_DIR}")
# Shared by patched engine sources and the product regression tests.
configure_file("${CMAKE_CURRENT_SOURCE_DIR}/src/engine/StableRandom.hpp"
               "${LIBSLIC3R_GEN_DIR}/libslic3r/StableRandom.hpp" COPYONLY)
configure_file("${CMAKE_CURRENT_SOURCE_DIR}/src/engine/LargeArray.hpp"
               "${LIBSLIC3R_GEN_DIR}/libslic3r/LargeArray.hpp" COPYONLY)
file(MAKE_DIRECTORY "${LIBSLIC3R_RELATIVE_GEN_DIR}")

# ─── Timestamp for build info ────────────────────────────────────────────────
# Deterministic: the commit date of the pinned upstream checkout, not the
# configure time. SLIC3R_BUILD_ID lands in libslic3r_version.h / buildinfo.h,
# which most of libslic3r includes; a wall-clock value rewrote them on every
# CMake re-run and (once ninja tracked header deps) recompiled all of
# libslic3r each time.
execute_process(
    COMMAND git -C "${UPSTREAM_ROOT}" log -1 --format=%cd "--date=format:%y-%m-%d %H:%M"
    OUTPUT_VARIABLE COMPILE_TIME
    OUTPUT_STRIP_TRAILING_WHITESPACE
    ERROR_QUIET
    RESULT_VARIABLE _owzx_pin_date_result)
if(NOT _owzx_pin_date_result EQUAL 0 OR COMPILE_TIME STREQUAL "")
    set(COMPILE_TIME "unknown")
endif()
set(SLIC3R_BUILD_TIME ${COMPILE_TIME})

# ─── 1. Generate libslic3r_version.h ─────────────────────────────────────────
# Provide default values for the version template variables
if(NOT DEFINED SLIC3R_APP_NAME)
    set(SLIC3R_APP_NAME "OrcaSlicer")
endif()
if(NOT DEFINED SLIC3R_APP_KEY)
    set(SLIC3R_APP_KEY "OrcaSlicer")
endif()
if(NOT DEFINED SLIC3R_APP_USE_FORDER)
    set(SLIC3R_APP_USE_FORDER "OrcaSlicer")
endif()
if(NOT DEFINED PROCESS_NAME)
    set(PROCESS_NAME "OrcaSlicer")
endif()
if(NOT DEFINED SLIC3R_VERSION)
    set(SLIC3R_VERSION "02.06.00.51")
endif()
if(NOT DEFINED OWZX_VERSION_MAJOR)
    set(OWZX_VERSION_MAJOR "2")
endif()
if(NOT DEFINED OWZX_VERSION_MINOR)
    set(OWZX_VERSION_MINOR "4")
endif()
if(NOT DEFINED OWZX_VERSION_PATCH)
    set(OWZX_VERSION_PATCH "0")
endif()
if(NOT DEFINED SLIC3R_BUILD_ID)
    set(SLIC3R_BUILD_ID "${SLIC3R_VERSION}-${COMPILE_TIME}")
endif()
# SoftFever_VERSION feeds the generated libslic3r_version.h and with it the
# GUI/CLI reported version and the update comparison. It has no default of
# its own: it derives from the authoritative OWZX_VERSION (CMakeLists.txt,
# injected from the release tag by mac-release.yml) so the reported version
# and the compared version can never diverge. An explicit override must
# match; otherwise the dual-version-identity problem returns.
if(NOT DEFINED OWZX_VERSION)
    message(FATAL_ERROR
        "OWZX_VERSION must be defined before BuildLibslic3rFromSource "
        "(CMakeLists.txt sets the default; release workflows inject the tag).")
endif()
if(NOT DEFINED SoftFever_VERSION)
    set(SoftFever_VERSION "${OWZX_VERSION}")
endif()
if(NOT SoftFever_VERSION STREQUAL OWZX_VERSION)
    message(FATAL_ERROR
        "SoftFever_VERSION (${SoftFever_VERSION}) must match the authoritative "
        "OWZX_VERSION (${OWZX_VERSION}); override OWZX_VERSION instead of "
        "SoftFever_VERSION to keep one version identity.")
endif()
if(NOT DEFINED ORCA_CHECK_GCODE_PLACEHOLDERS)
    set(ORCA_CHECK_GCODE_PLACEHOLDERS 0)
endif()
if(NOT DEFINED BBL_RELEASE_TO_PUBLIC)
    set(BBL_RELEASE_TO_PUBLIC 0)
endif()
if(NOT DEFINED BBL_INTERNAL_TESTING)
    set(BBL_INTERNAL_TESTING 0)
endif()
if(NOT DEFINED PROJECT_VERSION_EXTRA)
    set(PROJECT_VERSION_EXTRA "")
endif()
if(NOT DEFINED UPDATE_ONLINE_MACHINES)
    set(UPDATE_ONLINE_MACHINES 0)
endif()
if(NOT DEFINED DUMPTOOL_USER)
    set(DUMPTOOL_USER "")
endif()
if(NOT DEFINED DUMPTOOL_PASS)
    set(DUMPTOOL_PASS "")
endif()
if(NOT DEFINED DUMPTOOL_HOST)
    set(DUMPTOOL_HOST "")
endif()
if(NOT DEFINED DUMPTOOL_TO)
    set(DUMPTOOL_TO "")
endif()
set(AUTOMATION_TOOL 0)
set(AUTO_CONVERT_3MF 0)

# Configure the version header
configure_file(
    "${LIBSLIC3R_SRC_DIR}/libslic3r_version.h.in"
    "${LIBSLIC3R_GEN_DIR}/libslic3r_version.h"
    @ONLY
)

# Some upstream translation units include libslic3r_version.h via a relative
# path such as ../libslic3r/libslic3r_version.h, so mirror the generated header
# into the expected build-relative directory layout as well.
configure_file(
    "${LIBSLIC3R_SRC_DIR}/libslic3r_version.h.in"
    "${LIBSLIC3R_RELATIVE_GEN_DIR}/libslic3r_version.h"
    @ONLY
)

# ─── 1b. Generate buildinfo.h ─────────────────────────────────────────────────
# The upstream uses cmake/BuildInfoUtil.cmake with cmake/buildinfo.h.in.
# We replicate the essential generation with sensible defaults.
if(NOT DEFINED BUILD_OS)
    if(WIN32)
        set(BUILD_OS "win64")
    elseif(APPLE)
        set(BUILD_OS "macos")
    else()
        set(BUILD_OS "linux")
    endif()
endif()
if(NOT DEFINED APP_TYPE)
    set(APP_TYPE 0)
endif()
if(NOT DEFINED BIN_OUTPUT_DIR)
    set(BIN_OUTPUT_DIR "")
endif()
if(NOT DEFINED DEBUG_RESOURCES_DIR)
    set(DEBUG_RESOURCES_DIR "${BIN_OUTPUT_DIR}/Debug/resources/")
endif()
if(NOT DEFINED RELEASE_RESOURCES_DIR)
    set(RELEASE_RESOURCES_DIR "${BIN_OUTPUT_DIR}/Release/resources/")
endif()
if(NOT DEFINED MAIN_GIT_HASH)
    # Try to get from git
    execute_process(
        COMMAND git rev-parse HEAD
        WORKING_DIRECTORY "${UPSTREAM_ROOT}"
        OUTPUT_VARIABLE MAIN_GIT_HASH
        OUTPUT_STRIP_TRAILING_WHITESPACE
        ERROR_QUIET
        RESULT_VARIABLE _git_result
    )
    if(_git_result OR NOT MAIN_GIT_HASH)
        set(MAIN_GIT_HASH "unknown")
    endif()
endif()
if(NOT DEFINED SHIPPING_LEVEL)
    set(SHIPPING_LEVEL 0)
endif()
if(NOT DEFINED PROJECT_DLL_NAME_WIN32)
    set(PROJECT_DLL_NAME_WIN32 "OrcaSlicer")
endif()
if(NOT DEFINED CPACK_ORGANIZATION)
    set(CPACK_ORGANIZATION "")
endif()
if(NOT DEFINED BUNDLE_NAME)
    set(BUNDLE_NAME "")
endif()
if(NOT DEFINED CMAKE_MODULE_SOURCE_DIR)
    set(CMAKE_MODULE_SOURCE_DIR "")
endif()
set(BUILD_INFO_HEAD "BUILDINFO_H_")
set(__SUB_BUILD_INFO_DEFINE "")
# No module_info/build_info cmake files in our simplified build

# OrcaSlicer does not have buildinfo.h.in — generate a minimal stub
configure_file(
    "${CMAKE_SOURCE_DIR}/cmake/buildinfo.h.in.stub"
    "${LIBSLIC3R_GEN_DIR}/buildinfo.h"
    @ONLY
)

# ─── 2. Glob source files ─────────────────────────────────────────────────────
# CONFIGURE_DEPENDS (audit Q4): the globbed trees change out from under the
# build whenever the patch series or the submodule pin moves — CMake re-checks
# the globs at build time and regenerates instead of silently building a
# stale source list until someone re-configures by hand.
# Core libslic3r sources (from main directory)
file(GLOB LIBSLIC3R_SOURCES CONFIGURE_DEPENDS
    "${LIBSLIC3R_SRC_DIR}/*.cpp"
    "${LIBSLIC3R_SRC_DIR}/*.hpp"
)

# Algorithm subdirectory
file(GLOB LIBSLIC3R_ALGORITHM_SOURCES CONFIGURE_DEPENDS
    "${LIBSLIC3R_SRC_DIR}/Algorithm/*.cpp"
    "${LIBSLIC3R_SRC_DIR}/Algorithm/*.hpp"
)

# Arachne subdirectory (wall toolpaths)
file(GLOB LIBSLIC3R_ARACHNE_SOURCES CONFIGURE_DEPENDS
    "${LIBSLIC3R_SRC_DIR}/Arachne/*.cpp"
    "${LIBSLIC3R_SRC_DIR}/Arachne/*.hpp"
    "${LIBSLIC3R_SRC_DIR}/Arachne/BeadingStrategy/*.cpp"
    "${LIBSLIC3R_SRC_DIR}/Arachne/BeadingStrategy/*.hpp"
    "${LIBSLIC3R_SRC_DIR}/Arachne/utils/*.cpp"
    "${LIBSLIC3R_SRC_DIR}/Arachne/utils/*.hpp"
)

# CSGMesh subdirectory (header-only)
file(GLOB LIBSLIC3R_CSGMESH_SOURCES CONFIGURE_DEPENDS
    "${LIBSLIC3R_SRC_DIR}/CSGMesh/*.hpp"
)

# Execution subdirectory (header-only)
file(GLOB LIBSLIC3R_EXECUTION_SOURCES CONFIGURE_DEPENDS
    "${LIBSLIC3R_SRC_DIR}/Execution/*.hpp"
)

# Fill subdirectory (infill patterns)
file(GLOB LIBSLIC3R_FILL_SOURCES CONFIGURE_DEPENDS
    "${LIBSLIC3R_SRC_DIR}/Fill/*.cpp"
    "${LIBSLIC3R_SRC_DIR}/Fill/*.hpp"
    "${LIBSLIC3R_SRC_DIR}/Fill/Cross/*.cpp"
    "${LIBSLIC3R_SRC_DIR}/Fill/Cross/*.h"
    "${LIBSLIC3R_SRC_DIR}/Fill/Cross/*.hpp"
    "${LIBSLIC3R_SRC_DIR}/Fill/Lightning/*.cpp"
    "${LIBSLIC3R_SRC_DIR}/Fill/Lightning/*.hpp"
    "${LIBSLIC3R_SRC_DIR}/Fill/Quarter/*.cpp"
    "${LIBSLIC3R_SRC_DIR}/Fill/Quarter/*.h"
)

# Format subdirectory (file formats: 3mf, STL, OBJ, STEP, etc.)
file(GLOB LIBSLIC3R_FORMAT_SOURCES CONFIGURE_DEPENDS
    "${LIBSLIC3R_SRC_DIR}/Format/*.cpp"
    "${LIBSLIC3R_SRC_DIR}/Format/*.hpp"
)

# GCode subdirectory (G-code generation and processing)
file(GLOB LIBSLIC3R_GCODE_SOURCES CONFIGURE_DEPENDS
    "${LIBSLIC3R_SRC_DIR}/GCode/*.cpp"
    "${LIBSLIC3R_SRC_DIR}/GCode/*.hpp"
)

# Keep G-code export line information for non-Release LLDB debugging.
if(NOT MSVC AND NOT CMAKE_BUILD_TYPE STREQUAL "Release")
    set_source_files_properties("${LIBSLIC3R_SRC_DIR}/GCode.cpp"
        PROPERTIES COMPILE_OPTIONS "-g")
endif()

# Geometry subdirectory (geometry utilities)
file(GLOB LIBSLIC3R_GEOMETRY_SOURCES CONFIGURE_DEPENDS
    "${LIBSLIC3R_SRC_DIR}/Geometry/*.cpp"
    "${LIBSLIC3R_SRC_DIR}/Geometry/*.hpp"
)

# Interlocking subdirectory
file(GLOB LIBSLIC3R_INTERLOCKING_SOURCES CONFIGURE_DEPENDS
    "${LIBSLIC3R_SRC_DIR}/Interlocking/*.cpp"
    "${LIBSLIC3R_SRC_DIR}/Interlocking/*.hpp"
)

# Optimize subdirectory (header-only optimizers)
file(GLOB LIBSLIC3R_OPTIMIZE_SOURCES CONFIGURE_DEPENDS
    "${LIBSLIC3R_SRC_DIR}/Optimize/*.hpp"
)

# Shape subdirectory
file(GLOB LIBSLIC3R_SHAPE_SOURCES CONFIGURE_DEPENDS
    "${LIBSLIC3R_SRC_DIR}/Shape/*.cpp"
    "${LIBSLIC3R_SRC_DIR}/Shape/*.hpp"
)

# SLA subdirectory (SLA printing support)
file(GLOB LIBSLIC3R_SLA_SOURCES CONFIGURE_DEPENDS
    "${LIBSLIC3R_SRC_DIR}/SLA/*.cpp"
    "${LIBSLIC3R_SRC_DIR}/SLA/*.hpp"
)

# Tree supports / support material. Upstream replaced the legacy support_new/
# implementation with Support/ (the pinned baseline 0a3724ed2f has no
# support_new/ at all). Glob both trees into ONE variable explicitly — the
# previous double file(GLOB) onto the same variable silently discarded the
# support_new/ result when Support/ overwrote it (audit Q4). Behavior on the
# current pin is identical: support_new/ is empty, so only Support/ compiles.
file(GLOB LIBSLIC3R_SUPPORT_SOURCES CONFIGURE_DEPENDS
    "${LIBSLIC3R_SRC_DIR}/Support/*.cpp"
    "${LIBSLIC3R_SRC_DIR}/Support/*.hpp"
    "${LIBSLIC3R_SRC_DIR}/support_new/*.cpp"
    "${LIBSLIC3R_SRC_DIR}/support_new/*.hpp"
)

# Feature subdirectory (FuzzySkin, Interlocking)
file(GLOB LIBSLIC3R_FEATURE_SOURCES CONFIGURE_DEPENDS
    "${LIBSLIC3R_SRC_DIR}/Feature/*.cpp"
    "${LIBSLIC3R_SRC_DIR}/Feature/*.hpp"
    "${LIBSLIC3R_SRC_DIR}/Feature/FuzzySkin/*.cpp"
    "${LIBSLIC3R_SRC_DIR}/Feature/FuzzySkin/*.hpp"
    "${LIBSLIC3R_SRC_DIR}/Feature/Interlocking/*.cpp"
    "${LIBSLIC3R_SRC_DIR}/Feature/Interlocking/*.hpp"
)

# Combine all sources
set(ALL_LIBSLIC3R_SOURCES
    ${LIBSLIC3R_SOURCES}
    ${LIBSLIC3R_ALGORITHM_SOURCES}
    ${LIBSLIC3R_ARACHNE_SOURCES}
    ${LIBSLIC3R_CSGMESH_SOURCES}
    ${LIBSLIC3R_EXECUTION_SOURCES}
    ${LIBSLIC3R_FILL_SOURCES}
    ${LIBSLIC3R_FORMAT_SOURCES}
    ${LIBSLIC3R_GCODE_SOURCES}
    ${LIBSLIC3R_GEOMETRY_SOURCES}
    ${LIBSLIC3R_INTERLOCKING_SOURCES}
    ${LIBSLIC3R_OPTIMIZE_SOURCES}
    ${LIBSLIC3R_SHAPE_SOURCES}
    ${LIBSLIC3R_SLA_SOURCES}
    ${LIBSLIC3R_SUPPORT_SOURCES}
    ${LIBSLIC3R_FEATURE_SOURCES}
)

# Exclude files that are not in the upstream CMakeLists.txt source list
list(FILTER ALL_LIBSLIC3R_SOURCES EXCLUDE REGEX "GCodeSender\\.")
list(FILTER ALL_LIBSLIC3R_SOURCES EXCLUDE REGEX "ExPolygonCollection\\.")
list(FILTER ALL_LIBSLIC3R_SOURCES EXCLUDE REGEX "JumpPointSearch\\.")
list(FILTER ALL_LIBSLIC3R_SOURCES EXCLUDE REGEX "TryCatchSignalSEH\\.")
# CGAL sub-library sources — built separately as libslic3r_cgal_from_source
list(FILTER ALL_LIBSLIC3R_SOURCES EXCLUDE REGEX "/CutSurface\\.")
list(FILTER ALL_LIBSLIC3R_SOURCES EXCLUDE REGEX "/IntersectionPoints\\.")
list(FILTER ALL_LIBSLIC3R_SOURCES EXCLUDE REGEX "/MeshBoolean\\.")
list(FILTER ALL_LIBSLIC3R_SOURCES EXCLUDE REGEX "/TryCatchSignal\\.")
list(FILTER ALL_LIBSLIC3R_SOURCES EXCLUDE REGEX "/Triangulation\\.")
# TexturePainting (baseline 0a3724ed2f) pulls CGAL through
# TextureToColor/CgalUtils.hpp; compiled in the CGAL target below.
list(FILTER ALL_LIBSLIC3R_SOURCES EXCLUDE REGEX "/TexturePainting\\.")
list(FILTER ALL_LIBSLIC3R_SOURCES EXCLUDE REGEX "SLA/SupportTreeIGL\\.")
list(FILTER ALL_LIBSLIC3R_SOURCES EXCLUDE REGEX "Arachne/utils/ExtrusionJunction\\.cpp$")
# OWzx (Orca 2.5): TextureBake subdirectory is new in 2.5 (texture baking
# pipeline; boost-log/filesystem deps only) — the per-directory globs above
# predate it.
file(GLOB LIBSLIC3R_TEXTUREBAKE_SOURCES CONFIGURE_DEPENDS
    "${LIBSLIC3R_SRC_DIR}/TextureBake/*.cpp"
    "${LIBSLIC3R_SRC_DIR}/TextureBake/*.hpp"
)
list(APPEND ALL_LIBSLIC3R_SOURCES ${LIBSLIC3R_TEXTUREBAKE_SOURCES})

list(APPEND ALL_LIBSLIC3R_SOURCES
    "${LIBSLIC3R_GEN_DIR}/libslic3r_version.h"
    "${LIBSLIC3R_GEN_DIR}/buildinfo.h"
    # Phase 137: MeshBoolean_mcut_stub.cpp removed — the real MeshBoolean.cpp
    # is now compiled in libslic3r_cgal_from_source (Phase 136 re-enabled it),
    # which provides the mcut::make_boolean symbol. The stub would cause LNK2005.
)

# ─── Platform-specific sources ───────────────────────────────────────────────
if(WIN32)
    # Windows-specific sources (automation, baseline testing)
    # Note: OrcaSlicer may not have all of these; only add if they exist
    set(_WIN32_OPTIONAL_SOURCES
        "${LIBSLIC3R_SRC_DIR}/baseline.hpp"
        "${LIBSLIC3R_SRC_DIR}/baseline.cpp"
        "${LIBSLIC3R_SRC_DIR}/baselineorcinput.hpp"
        "${LIBSLIC3R_SRC_DIR}/baselineorcinput.cpp"
        "${LIBSLIC3R_SRC_DIR}/UnittestFlow.cpp"
        "${LIBSLIC3R_SRC_DIR}/UnittestFlow.hpp"
        "${LIBSLIC3R_SRC_DIR}/AutomationMgr.hpp"
        "${LIBSLIC3R_SRC_DIR}/AutomationMgr.cpp"
    )
    foreach(_src ${_WIN32_OPTIONAL_SOURCES})
        if(EXISTS "${_src}")
            list(APPEND ALL_LIBSLIC3R_SOURCES "${_src}")
        endif()
    endforeach()
endif()

if(APPLE)
    # Apple-specific Objective-C++ sources
    list(APPEND ALL_LIBSLIC3R_SOURCES
        "${LIBSLIC3R_SRC_DIR}/MacUtils.mm"
        "${LIBSLIC3R_SRC_DIR}/Format/ModelIO.hpp"
        "${LIBSLIC3R_SRC_DIR}/Format/ModelIO.mm"
    )
endif()

# OpenVDBUtils.cpp is already in the core glob. Hollowing.cpp depends on
# its symbols even when the SLA gizmos are not exposed in the UI.
if(NOT WIN32)
    find_package(OpenVDB CONFIG REQUIRED)
endif()

# ─── 3. Find external packages (from pre-built deps) ─────────────────────────
if(WIN32)
    # OrcaSlicer's Windows dependency build uses static Boost with the shared CRT.
    set(Boost_USE_STATIC_LIBS ON)
    set(Boost_USE_STATIC_RUNTIME OFF)
endif()
find_package(Boost 1.84 REQUIRED COMPONENTS
    system filesystem thread log log_setup locale regex
    chrono atomic date_time iostreams program_options)
find_package(TBB REQUIRED CONFIG)
find_package(OpenSSL REQUIRED)
find_package(ZLIB REQUIRED)
find_package(PNG REQUIRED)
find_package(JPEG REQUIRED)
find_package(cereal CONFIG REQUIRED)
if(TARGET cereal AND NOT TARGET cereal::cereal)
    add_library(cereal::cereal ALIAS cereal)
endif()
find_package(NLopt CONFIG REQUIRED)
find_package(EXPAT REQUIRED)
set(OWZX_DRACO_TARGET "")
find_package(draco CONFIG QUIET)
if(NOT draco_FOUND)
    list(APPEND CMAKE_MODULE_PATH "${UPSTREAM_ROOT}/cmake/modules")
    find_package(draco QUIET)
endif()
if(TARGET draco AND NOT TARGET draco::draco)
    add_library(draco::draco ALIAS draco)
endif()
if(TARGET draco::draco)
    set(OWZX_DRACO_TARGET draco::draco)
else()
    message(STATUS "draco not found; continuing without draco link target")
endif()

list(APPEND CMAKE_MODULE_PATH "${UPSTREAM_ROOT}/cmake/modules")
if(WIN32)
    # The pinned deps install static OpenVDB with Blosc and IlmBase.
    # Use the matching upstream find module after Boost, TBB and zlib.
    set(OPENVDB_USE_STATIC_LIBS ON)
    set(USE_BLOSC ON)
    find_package(OpenVDB 5.0 MODULE REQUIRED COMPONENTS openvdb)
endif()

# libnoise: prefer OrcaSlicer's deps prefix; fall back to the local vcpkg layout.
# Phase 142 fix (revised v5.2): the upstream Findlibnoise.cmake module can leave
# LIBNOISE_INCLUDE_DIR as the LIBNOISE_INCLUDE_DIR-NOTFOUND sentinel, which
# then propagates through noise::noise's INTERFACE_INCLUDE_DIRECTORIES and
# (now that OpenVDB pulls more transitive includes into libslic3r_from_source)
# triggers CMake's strict non-existent path check on dependent targets.
#
# Original Phase 142 fix unconditionally forced the cache to the vcpkg path
# when LIBNOISE_INCLUDE_DIR was empty — but on CI the vcpkg_installed path is
# never populated (libnoise ships from DEPS_PREFIX), so the force-set landed
# on a non-existent path and broke the configure step (v5.1/v5.2 tag builds).
#
# Correct contract: only fall back to a known-good path that ACTUALLY EXISTS.
# Priority: (1) existing cached value if it points at a real dir; (2) DEPS_PREFIX
# (where CI/local both ship libnoise); (3) VCPKG_INSTALLED_DIR (local dev only);
# (4) the NOTFOUND sentinel itself only if nothing exists.
# Resolve inline (no function — direct scope) so the value survives the
# subsequent find_package call. The original function-based approach let the
# variable leak out of scope when find_package ran its own module code.
set(_libnoise_dep_inc "")
set(_libnoise_vcpkg_inc "")
if(EXISTS "${DEPS_PREFIX}/include/libnoise/noise.h")
    set(_libnoise_dep_inc "${DEPS_PREFIX}/include")
endif()
if(EXISTS "${VCPKG_INSTALLED_DIR}/include/libnoise/noise.h")
    set(_libnoise_vcpkg_inc "${VCPKG_INSTALLED_DIR}/include")
endif()
# Priority: cached valid → DEPS_PREFIX → VCPKG_INSTALLED_DIR → empty
set(_libnoise_inc "")
if(DEFINED LIBNOISE_INCLUDE_DIR AND EXISTS "${LIBNOISE_INCLUDE_DIR}")
    set(_libnoise_inc "${LIBNOISE_INCLUDE_DIR}")
elseif(_libnoise_dep_inc)
    set(_libnoise_inc "${_libnoise_dep_inc}")
elseif(_libnoise_vcpkg_inc)
    set(_libnoise_inc "${_libnoise_vcpkg_inc}")
endif()
if(_libnoise_inc)
    set(LIBNOISE_INCLUDE_DIR "${_libnoise_inc}" CACHE PATH "" FORCE)
endif()
find_package(libnoise QUIET)
if(NOT libnoise_FOUND)
    if(NOT TARGET noise::noise)
        add_library(noise::noise INTERFACE IMPORTED GLOBAL)
    endif()
    if(_libnoise_inc)
        set_target_properties(noise::noise PROPERTIES
            INTERFACE_INCLUDE_DIRECTORIES "${_libnoise_inc}"
        )
    endif()
    # 8b93cc5df baseline: FuzzySkin.cpp links the noise modules, so an
    # include-only fallback is no longer enough -- the symbols are mandatory
    # at link time. The upstream Find module only knows libnoise* names while
    # the vcpkg layout ships noise.lib, so locate the import library in the
    # known dep roots explicitly and wire it through INTERFACE_LINK_LIBRARIES
    # (legal on an imported INTERFACE target, so cached target types stay
    # irrelevant). The runtime DLL is copied next to the executables at
    # configure time; the gate's Deploy stage already copies noise.dll for
    # the deployed bundle.
    set(_libnoise_lib_candidates "")
    foreach(_libnoise_root IN ITEMS "${DEPS_PREFIX}" "${VCPKG_INSTALLED_DIR}")
        if(_libnoise_root)
            foreach(_libnoise_name IN ITEMS libnoise.lib noise.lib libnoise_static.lib noise_static.lib
                                             libnoise.a noise.a libnoise.dylib)
                if(EXISTS "${_libnoise_root}/lib/${_libnoise_name}")
                    list(APPEND _libnoise_lib_candidates "${_libnoise_root}/lib/${_libnoise_name}")
                    break()
                endif()
            endforeach()
        endif()
    endforeach()
    if(_libnoise_lib_candidates)
        list(GET _libnoise_lib_candidates 0 _libnoise_lib)
        set_property(TARGET noise::noise APPEND PROPERTY
            INTERFACE_LINK_LIBRARIES "${_libnoise_lib}")
        cmake_path(GET _libnoise_lib PARENT_PATH _libnoise_lib_dir)
        cmake_path(GET _libnoise_lib_dir PARENT_PATH _libnoise_root_dir)
        if(EXISTS "${_libnoise_root_dir}/bin/noise.dll")
            file(COPY_FILE "${_libnoise_root_dir}/bin/noise.dll"
                "${CMAKE_BINARY_DIR}/noise.dll")
        endif()
        message(STATUS "libnoise headers only; linking ${_libnoise_lib}")
    else()
        message(STATUS "libnoise not found; continuing without a binary dependency")
    endif()
endif()

# GMP/MPFR for CGAL
set(GMP_INCLUDE_DIR "${DEPS_PREFIX}/include" CACHE PATH "")
set(MPFR_INCLUDE_DIR "${DEPS_PREFIX}/include" CACHE PATH "")
if(APPLE)
    # macOS (Homebrew): gmp/mpfr live in their own opt prefixes, not in the
    # OCCT-only DEPS_PREFIX. find_library prefers the dylib; the .a archives
    # in the same dir are the fallback.
    find_library(GMP_LIB NAMES gmp HINTS /opt/homebrew/opt/gmp/lib /usr/local/opt/gmp/lib)
    find_library(MPFR_LIB NAMES mpfr HINTS /opt/homebrew/opt/mpfr/lib /usr/local/opt/mpfr/lib)
    find_path(GMP_INC_DIR gmp.h HINTS /opt/homebrew/opt/gmp/include /usr/local/opt/gmp/include)
    find_path(MPFR_INC_DIR mpfr.h HINTS /opt/homebrew/opt/mpfr/include /usr/local/opt/mpfr/include)
    set(GMP_LIBRARIES "${GMP_LIB}" CACHE FILEPATH "")
    set(MPFR_LIBRARIES "${MPFR_LIB}" CACHE FILEPATH "")
    set(GMP_INCLUDE_DIR "${GMP_INC_DIR}" CACHE PATH "")
    set(MPFR_INCLUDE_DIR "${MPFR_INC_DIR}" CACHE PATH "")
elseif(UNIX)
    # The deps superbuild installs the static Linux names on UNIX
    # (libgmp.a / libmpfr.a); the .lib suffixed names are the Windows
    # import-library convention.
    set(GMP_LIBRARIES "${DEPS_PREFIX}/lib/libgmp.a" CACHE FILEPATH "")
    set(MPFR_LIBRARIES "${DEPS_PREFIX}/lib/libmpfr.a" CACHE FILEPATH "")
else()
    set(GMP_LIBRARIES "${DEPS_PREFIX}/lib/libgmp-10.lib" CACHE FILEPATH "")
    set(MPFR_LIBRARIES "${DEPS_PREFIX}/lib/libmpfr-4.lib" CACHE FILEPATH "")
endif()
set(CGAL_DO_NOT_WARN_ABOUT_CMAKE_BUILD_TYPE ON CACHE BOOL "" FORCE)
find_package(CGAL REQUIRED CONFIG)

# The pinned Windows deps build static opencv_world. The OpenCV Windows
# dispatcher only searches staticlib when OpenCV_STATIC is enabled. Its
# component list is not a substitute for the actual static world target.
if(WIN32)
    set(OpenCV_STATIC ON)
    # The OpenCV 4.6 dispatcher stops at MSVC 19.4x. Locate the actual
    # x64 static package for newer toolsets, without modifying the shared
    # dependency prefix or letting a cached dispatcher override the kit.
    if(MSVC AND MSVC_VERSION GREATER_EQUAL 1950 AND
       CMAKE_CXX_COMPILER_ARCHITECTURE_ID STREQUAL "x64")
        foreach(_vc IN ITEMS vc18 vc17 vc16 vc15 vc14)
            set(_cv_dir "${DEPS_PREFIX}/x64/${_vc}/staticlib")
            if(EXISTS "${_cv_dir}/OpenCVConfig.cmake")
                set(OpenCV_DIR "${_cv_dir}")
                break()
            endif()
        endforeach()
    endif()
    find_package(OpenCV CONFIG REQUIRED PATHS "${DEPS_PREFIX}" NO_DEFAULT_PATH)
    if(OpenCV_SHARED)
        message(FATAL_ERROR "Expected static OpenCV from ${DEPS_PREFIX}, got ${OpenCV_DIR}")
    endif()
else()
    find_package(OpenCV CONFIG REQUIRED COMPONENTS core imgcodecs imgproc
        PATHS /usr/lib/x86_64-linux-gnu/cmake/opencv4 /usr/local/lib/cmake/opencv4)
endif()

if(WIN32 AND TARGET opencv_world)
    set(OWZX_OPENCV_TARGETS opencv_world)
else()
    set(OWZX_OPENCV_TARGETS opencv_core opencv_imgcodecs opencv_imgproc)
endif()
foreach(_cv_target IN LISTS OWZX_OPENCV_TARGETS)
    if(NOT TARGET ${_cv_target})
        message(FATAL_ERROR "OpenCV config ${OpenCV_DIR} did not export ${_cv_target}")
    endif()
    if(WIN32 AND CMAKE_BUILD_TYPE STREQUAL "Release")
        get_target_property(_cv_lib ${_cv_target} IMPORTED_LOCATION_RELEASE)
        if(NOT EXISTS "${_cv_lib}")
            message(FATAL_ERROR "Missing Release library for ${_cv_target} in ${OpenCV_DIR}: ${_cv_lib}")
        endif()
        # NO_DEFAULT_PATH alone does not reject a stale cached OpenCV_DIR.
        file(RELATIVE_PATH _cv_rel "${DEPS_PREFIX}" "${_cv_lib}")
        if(IS_ABSOLUTE "${_cv_rel}" OR _cv_rel MATCHES "^[.][.](/|$)")
            message(FATAL_ERROR "OpenCV library outside ${DEPS_PREFIX}: ${_cv_lib}")
        endif()
        message(STATUS "OpenCV ${_cv_target} Release: ${_cv_lib}")
    endif()
endforeach()

# Link the same APIs as TexturePainting.cpp before compiling the full engine.
# Recheck on reconfigure so a replaced dependency cache cannot reuse a pass.
include(CheckCXXSourceCompiles)
function(owzx_check_opencv_link)
    set(CMAKE_TRY_COMPILE_TARGET_TYPE EXECUTABLE)
    if(CMAKE_BUILD_TYPE)
        set(CMAKE_TRY_COMPILE_CONFIGURATION "${CMAKE_BUILD_TYPE}")
    endif()
    set(CMAKE_REQUIRED_INCLUDES "${OpenCV_INCLUDE_DIRS}")
    set(CMAKE_REQUIRED_LIBRARIES ${OWZX_OPENCV_TARGETS} PNG::PNG JPEG::JPEG ZLIB::ZLIB)
    unset(OWZX_OPENCV_TEXTURE_LINKS CACHE)
    check_cxx_source_compiles([=[
        #include <opencv2/imgcodecs.hpp>
        #include <opencv2/imgproc.hpp>
        int main() {
            cv::Mat bytes, bgr;
            cv::Mat decoded = cv::imdecode(bytes, cv::IMREAD_COLOR);
            cv::cvtColor(decoded, bgr, cv::COLOR_RGB2BGR);
            return bgr.empty();
        }
    ]=] OWZX_OPENCV_TEXTURE_LINKS)
    if(NOT OWZX_OPENCV_TEXTURE_LINKS)
        message(FATAL_ERROR "Cannot link texture decoding (Mat, imdecode, cvtColor) with OpenCV ${OpenCV_VERSION} from ${OpenCV_DIR}: ${OWZX_OPENCV_TARGETS}")
    endif()
endfunction()
owzx_check_opencv_link()

# ─── 4. Build embedded deps from source ─────────────────────────────────────
include("${CMAKE_SOURCE_DIR}/cmake/BuildDepsFromSource.cmake")

# Get Windows headers and import libraries from the same OCCT package.
if(WIN32)
    set(OpenCASCADE_DIR "")
    foreach(_occt_config_dir IN ITEMS
        "${DEPS_PREFIX}/lib/cmake/occt"
        "${DEPS_PREFIX}/lib/cmake/opencascade"
        "${DEPS_PREFIX}/cmake"
    )
        if(EXISTS "${_occt_config_dir}/OpenCASCADEConfig.cmake")
            set(OpenCASCADE_DIR "${_occt_config_dir}")
            break()
        endif()
    endforeach()
    if(NOT OpenCASCADE_DIR)
        message(FATAL_ERROR "OpenCASCADE package not installed in DEPS_PREFIX: ${DEPS_PREFIX}")
    endif()
    find_package(OpenCASCADE CONFIG REQUIRED PATHS "${OpenCASCADE_DIR}" NO_DEFAULT_PATH)
    set(OCCT_INC_DIR "${OpenCASCADE_INCLUDE_DIR}")
else()
    set(OCCT_LIB_DIR "${DEPS_PREFIX}/lib")
    set(OCCT_INC_DIR "${DEPS_PREFIX}/include/opencascade")
endif()

# Create aliases with _imported suffix for compatibility
add_library(admesh_imported ALIAS admesh_from_source)
add_library(clipper_imported ALIAS clipper_from_source)
add_library(clipper2_imported ALIAS clipper2_from_source)
add_library(glu_libtess_imported ALIAS glu_libtess_from_source)
add_library(libnest2d_imported ALIAS libnest2d_from_source)
add_library(mcut_imported ALIAS mcut_from_source)
add_library(miniz_imported ALIAS miniz_from_source)
add_library(nowide_imported ALIAS nowide_from_source)
add_library(qoi_imported ALIAS qoi_from_source)
add_library(semver_imported ALIAS semver_from_source)
add_library(qhull_imported ALIAS qhull_from_source)
if(TARGET qhullcpp_from_source)
    add_library(qhullcpp_imported ALIAS qhullcpp_from_source)
endif()
if(TARGET assimp_from_source)
    add_library(assimp_imported ALIAS assimp_from_source)
endif()
if(TARGET cr_tpms_from_source)
    add_library(cr_tpms_imported ALIAS cr_tpms_from_source)
endif()
add_library(libigl_imported ALIAS libigl_from_source)

# tbb_libs - TBB wrapper target (create if not exists)
if(NOT TARGET tbb_libs)
    add_library(tbb_libs INTERFACE)
    target_link_libraries(tbb_libs INTERFACE TBB::tbb TBB::tbbmalloc)
endif()

# ─── 5. Create libslic3r_cgal static library ─────────────────────────────────
# CGAL-dependent sources are in a separate library to isolate CGAL compile options
set(LIBSLIC3R_CGAL_SOURCES
    "${LIBSLIC3R_SRC_DIR}/CutSurface.hpp"
    "${LIBSLIC3R_SRC_DIR}/CutSurface.cpp"
    "${LIBSLIC3R_SRC_DIR}/IntersectionPoints.hpp"
    "${LIBSLIC3R_SRC_DIR}/IntersectionPoints.cpp"
    "${LIBSLIC3R_SRC_DIR}/TryCatchSignal.hpp"
    "${LIBSLIC3R_SRC_DIR}/TryCatchSignal.cpp"
    "${LIBSLIC3R_SRC_DIR}/Triangulation.hpp"
    "${LIBSLIC3R_SRC_DIR}/Triangulation.cpp"
)

# MeshBoolean — Phase 136 (CGAL-01): previously excluded under the assumption
# CGAL 5.6+ was required, but MeshBoolean.cpp uses corefinement.h (available
# since CGAL 5.4) not corefine_and_constructions.h. Re-enabling to test.
list(APPEND LIBSLIC3R_CGAL_SOURCES
    "${LIBSLIC3R_SRC_DIR}/MeshBoolean.hpp"
    "${LIBSLIC3R_SRC_DIR}/MeshBoolean.cpp"
)

# TexturePainting/TextureToColor (upstream 0a3724ed2f) — vertex-painting and
# textured-model support; TextureToColor/CgalUtils.hpp + Repair.hpp need CGAL,
# so they compile in this target (upstream keeps them in libslic3r proper,
# which carries CGAL includes there).
list(APPEND LIBSLIC3R_CGAL_SOURCES
    "${LIBSLIC3R_SRC_DIR}/TexturePainting.hpp"
    "${LIBSLIC3R_SRC_DIR}/TexturePainting.cpp"
    "${LIBSLIC3R_SRC_DIR}/TextureToColor/TextureToColor.hpp"
    "${LIBSLIC3R_SRC_DIR}/TextureToColor/TextureToColor.cpp"
    "${LIBSLIC3R_SRC_DIR}/TextureToColor/ColorUtils.hpp"
    "${LIBSLIC3R_SRC_DIR}/TextureToColor/ColorUtils.cpp"
)

add_library(libslic3r_cgal_from_source STATIC ${LIBSLIC3R_CGAL_SOURCES})

# Debug info for crash address resolution
if(MSVC)
    target_compile_options(libslic3r_cgal_from_source PRIVATE /Zi)
    # Treat source files as UTF-8 (see note on libslic3r_from_source below).
    target_compile_options(libslic3r_cgal_from_source PRIVATE /utf-8)
endif()

# Compile definitions needed by CGAL-dependent sources
target_compile_definitions(libslic3r_cgal_from_source PRIVATE
    CGAL_LINKED_WITH_TBB
    _USE_MATH_DEFINES
    NOMINMAX
    BOOST_ALL_NO_LIB
    BOOST_SYSTEM_USE_UTF8
)
if(MSVC)
    target_compile_definitions(libslic3r_cgal_from_source PRIVATE BOOST_USE_WINAPI_VERSION=0x602)
endif()

target_include_directories(libslic3r_cgal_from_source PRIVATE
    "${LIBSLIC3R_SRC_DIR}"
    "${LIBSLIC3R_GEN_DIR}"
    "${UPSTREAM_SRC}"
    # TexturePainting.cpp (upstream 0a3724ed2f) includes Model.hpp, whose
    # Format/STEP.hpp chain pulls OCCT headers (XCAFDoc_DocumentTool.hxx).
    # The main target gets this path via its SYSTEM PUBLIC block below.
    # Windows installs <inc>/occt, UNIX <inc>/opencascade.
    "${OCCT_INC_DIR}"
)

# Get CGAL target for linking
get_target_property(_cgal_tgt CGAL::CGAL ALIASED_TARGET)
if(NOT TARGET ${_cgal_tgt})
    set(_cgal_tgt CGAL::CGAL)
endif()

# Reset CGAL compile options propagation (same as upstream)
get_target_property(_cgal_opts ${_cgal_tgt} INTERFACE_COMPILE_OPTIONS)
if(_cgal_opts)
    set(_cgal_opts_bad "${_cgal_opts}")
    set(_cgal_opts_good "${_cgal_opts}")
    list(FILTER _cgal_opts_bad INCLUDE REGEX "frounding-math")
    list(FILTER _cgal_opts_good EXCLUDE REGEX "frounding-math")
    set_target_properties(${_cgal_tgt} PROPERTIES INTERFACE_COMPILE_OPTIONS "${_cgal_opts_good}")
    target_compile_options(libslic3r_cgal_from_source PRIVATE "${_cgal_opts_bad}")
endif()

# Let Boost's imported targets select their ABI. The Windows deps contain
# static Boost, while the macOS kit supplies shared libraries.
if(WIN32)
    get_target_property(_cgal_defs ${_cgal_tgt} INTERFACE_COMPILE_DEFINITIONS)
    if(_cgal_defs)
        list(FILTER _cgal_defs EXCLUDE REGEX "BOOST_ALL_DYN_LINK")
        set_target_properties(${_cgal_tgt} PROPERTIES INTERFACE_COMPILE_DEFINITIONS "${_cgal_defs}")
    endif()
endif()

# Get CGAL include directories for later use
get_target_property(_cgal_inc CGAL::CGAL INTERFACE_INCLUDE_DIRECTORIES)
if(NOT _cgal_inc)
    set(_cgal_inc "${DEPS_PREFIX}/include")
endif()

# System include directories needed by CGAL-dependent sources
target_include_directories(libslic3r_cgal_from_source SYSTEM PRIVATE
    ${_cgal_inc}
)

target_include_directories(libslic3r_cgal_from_source SYSTEM PRIVATE ${OpenCV_INCLUDE_DIRS})
target_link_libraries(libslic3r_cgal_from_source PRIVATE ${OWZX_OPENCV_TARGETS})

target_link_libraries(libslic3r_cgal_from_source PRIVATE
    Boost::log
    ${_cgal_tgt}
    Eigen3::Eigen
    admesh_imported          # Provides ${UPSTREAM_DEPS} include (admesh/stl.h, semver/semver.h, etc.)
    libigl_imported
    mcut_imported
    tbb_libs
)

if(TARGET cereal::cereal)
    target_link_libraries(libslic3r_cgal_from_source PRIVATE cereal::cereal)
endif()

if(MSVC AND "${CMAKE_SIZEOF_VOID_P}" STREQUAL "4")  # 32-bit MSVC workaround
    target_compile_definitions(libslic3r_cgal_from_source PRIVATE CGAL_DO_NOT_USE_MPZF)
endif()

# ─── 6. Create the main libslic3r static library ──────────────────────────────
add_library(libslic3r_from_source STATIC
    ${ALL_LIBSLIC3R_SOURCES}
)

# Follow MSVC /fp:precise for geometric decisions that feed integer coordinates,
# visibility ranks and feed rates. Leave explicit SIMD intrinsics intact.
if(NOT MSVC AND CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    foreach(source IN ITEMS
            ShortEdgeCollapse.cpp NormalUtils.cpp TriangleMesh.cpp TriangleMeshSlicer.cpp
            TriangleSetSampling.cpp GCode/SeamPlacer.cpp GCode/CoolingBuffer.cpp
            GCodeWriter.cpp GCode.cpp Fill/Fill.cpp Fill/FillRectilinear.cpp
            MultiPoint.cpp Support/TreeSupport.cpp Arachne/SkeletalTrapezoidation.cpp)
        set_property(SOURCE "${LIBSLIC3R_SRC_DIR}/${source}"
                     APPEND PROPERTY COMPILE_OPTIONS -ffp-contract=off)
    endforeach()
endif()

# MinGW big-obj workaround
if(MINGW)
    target_compile_options(libslic3r_from_source PRIVATE -Wa,-mbig-obj)
endif()

# Compile definitions
# CGAL's Kd_tree layout must match the CGAL object library in every consumer.
target_compile_definitions(libslic3r_from_source PUBLIC
    CGAL_LINKED_WITH_TBB
    USE_TBB
    TBB_USE_CAPTURED_EXCEPTION=0
    _USE_MATH_DEFINES
    BOOST_ALL_NO_LIB
    BOOST_SYSTEM_USE_UTF8
    NOMINMAX
)
# The pinned Windows deps install static Expat. Its headers otherwise use dllimport.
if(WIN32)
    target_compile_definitions(libslic3r_from_source PUBLIC XML_STATIC)
endif()
# Windows-only definitions. _WIN32 on g++/oneTBB pulls intrin.h/ntverp.h
# (MSVC-only headers) and breaks the build; UNICODE/_CRT_* are MSVC CRT
# silencers with no meaning on gcc.
if(MSVC)
    target_compile_definitions(libslic3r_from_source PUBLIC
        _WIN32
        _WIN32_WINNT=0x0601
        BOOST_USE_WINAPI_VERSION=0x602
        _CRT_SECURE_NO_WARNINGS
        _SCL_SECURE_NO_WARNINGS
        # Mirrors upstream libslic3r defs (baseline 0a3724ed2f): the empty value
        # matches sources that define WIN32_LEAN_AND_MEAN themselves
        # (BlacklistedLibraryCheck.hpp includes windows.h).
        WIN32_LEAN_AND_MEAN=
        UNICODE
        _UNICODE
    )
endif()

# Include directories
target_include_directories(libslic3r_from_source
    PRIVATE
        "${LIBSLIC3R_SRC_DIR}"
        "${LIBSLIC3R_GEN_DIR}"
    PUBLIC
        "${UPSTREAM_SRC}"          # For #include <libslic3r/xxx>
        "${LIBSLIC3R_GEN_DIR}"     # Generated headers
)

# System include directories (external dependencies found via find_package)
# Header-only deps (ankerl, nlohmann, fast_float, nanosvg, stb_dxt, libigl)
# are provided by linking their INTERFACE targets from BuildDepsFromSource.cmake.
# Eigen3 is provided by find_package(Eigen3) via vcpkg.
# admesh, clipper include dirs come via their PUBLIC target_include_directories.
target_include_directories(libslic3r_from_source SYSTEM PUBLIC
    ${Boost_INCLUDE_DIRS}
    ${_cgal_inc}
    ${EXPAT_INCLUDE_DIRS}
    "${OCCT_INC_DIR}"
    # AssimpImport.cpp (upstream 0a3724ed2f) includes <assimp/*>; the
    # assimp_from_source imported target ships no interface include dir.
    "${DEPS_PREFIX}/include"
)
# UNIX: the deps tree carries no assimp; AssimpImport.cpp needs its headers
# — consume the distro package (libassimp-dev) when present.
if(UNIX AND EXISTS "/usr/include/assimp/Importer.hpp")
    target_include_directories(libslic3r_from_source SYSTEM PUBLIC /usr/include)
    target_link_libraries(libslic3r_from_source PUBLIC assimp)
endif()

# Link header-only INTERFACE targets — their SYSTEM INTERFACE include dirs
# propagate automatically to libslic3r_from_source and all consumers.
target_link_libraries(libslic3r_from_source PUBLIC
    ankerl_from_source
    nlohmann_from_source
    fast_float_from_source
    nanosvg_from_source
    stb_dxt_from_source
    libigl_from_source
    Eigen3::Eigen
)

# OCCT toolkit order follows pinned OrcaSlicer. Older packages have separate
# STEP toolkits, while modern packages export TKDESTEP and TKDE.
set(OCCT_LIBS
    TKXCAF       TKXSBase     TKVCAF       TKCAF        TKLCAF
    TKCDF        TKV3d        TKService    TKMesh       TKBO
    TKPrim       TKHLR        TKShHealing  TKTopAlgo    TKGeomAlgo
    TKBRep       TKGeomBase   TKG3d        TKG2d        TKMath
    TKernel
)
if(WIN32 AND TARGET TKDESTEP)
    list(INSERT OCCT_LIBS 0 TKDESTEP TKDE)
elseif(APPLE)
    list(INSERT OCCT_LIBS 0 TKDESTEP)
else()
    list(INSERT OCCT_LIBS 0 TKXDESTEP TKSTEP TKSTEP209 TKSTEPAttr TKSTEPBase)
endif()

if(WIN32)
    foreach(_toolkit IN LISTS OCCT_LIBS)
        if(NOT TARGET "${_toolkit}")
            message(FATAL_ERROR "OpenCASCADE package ${OpenCASCADE_DIR} lacks required toolkit ${_toolkit}")
        endif()
    endforeach()

    # Resolve runtime files from the same imported targets as the link.
    # This preserves the installed toolkit set and its configuration paths.
    set(OWZX_OCCT_RUNTIME_DLLS "")
    foreach(_toolkit IN LISTS OpenCASCADE_LIBRARIES)
        if(TARGET "${_toolkit}")
            get_target_property(_toolkit_type "${_toolkit}" TYPE)
            if(_toolkit_type STREQUAL "SHARED_LIBRARY")
                list(APPEND OWZX_OCCT_RUNTIME_DLLS "$<TARGET_FILE:${_toolkit}>")
            endif()
        endif()
    endforeach()
endif()

set(_delayload_libs "")

# Only delay-load cr_tpms_library (closed-source TPMS infill DLL)
if(TARGET cr_tpms_imported)
    list(APPEND _delayload_libs "/DELAYLOAD:cr_tpms_library.dll")
endif()

# ─── 8. Link all dependencies to libslic3r_from_source ───────────────────────
target_link_libraries(libslic3r_from_source PUBLIC
    # Embedded deps from upstream build
    admesh_imported
    clipper_imported
    clipper2_imported
    glu_libtess_imported
    libnest2d_imported
    mcut_imported
    miniz_imported
    nowide_imported
    qoi_imported
    semver_imported
    libigl_imported
    # CGAL-dependent sources
    libslic3r_cgal_from_source
    # External deps - Boost
    Boost::system
    Boost::filesystem
    Boost::thread
    Boost::log
    Boost::log_setup
    Boost::locale
    Boost::regex
    Boost::chrono
    Boost::atomic
    Boost::date_time
    Boost::iostreams
    Boost::program_options
    # TBB
    TBB::tbb
    TBB::tbbmalloc
    # Other external deps
    cereal::cereal
    ${EXPAT_LIBRARIES}
    PNG::PNG
    ZLIB::ZLIB
    JPEG::JPEG
    OpenSSL::SSL
    OpenSSL::Crypto
    ${GMP_LIBRARIES}
    ${MPFR_LIBRARIES}
    NLopt::nlopt
    ${OWZX_DRACO_TARGET}
    noise::noise
    ${CMAKE_DL_LIBS}
    # CGAL (for main library too)
    ${_cgal_tgt}
)
if(TARGET qhullcpp_imported)
    # Both archives define qh_fprintf. The C++ wrapper uses (FILE *)1 as
    # qh_FILEstderr, which the C implementation would pass to the CRT on
    # e.g. a planar hull. Resolve the wrapper's callback before the C archive.
    target_link_libraries(libslic3r_from_source PUBLIC qhullcpp_imported)
    if(MSVC)
        if(CMAKE_SIZEOF_VOID_P EQUAL 4)
            target_link_options(libslic3r_from_source INTERFACE "/INCLUDE:_qh_fprintf")
        else()
            target_link_options(libslic3r_from_source INTERFACE "/INCLUDE:qh_fprintf")
        endif()
    endif()
endif()
target_link_libraries(libslic3r_from_source PUBLIC qhull_imported)
if(TARGET assimp_imported)
    target_link_libraries(libslic3r_from_source PUBLIC assimp_imported)
endif()
if(TARGET cr_tpms_imported)
    target_link_libraries(libslic3r_from_source PUBLIC cr_tpms_imported)
endif()

if(WIN32)
    target_link_libraries(libslic3r_from_source PUBLIC ${OCCT_LIBS})
else()
    foreach(_occt_lib IN LISTS OCCT_LIBS)
        if(APPLE)
            target_link_libraries(libslic3r_from_source PUBLIC "${OCCT_LIB_DIR}/lib${_occt_lib}.dylib")
        else()
            target_link_libraries(libslic3r_from_source PUBLIC "${OCCT_LIB_DIR}/lib${_occt_lib}.a")
        endif()
    endforeach()
endif()

# Platform-specific libraries
if(WIN32)
    target_link_libraries(libslic3r_from_source PUBLIC Psapi.lib bcrypt.lib Crypt32.lib)
endif()
if(UNIX AND NOT APPLE)
    # OCCT's TKService (Font_FontMgr) references fontconfig. GNU ld resolves
    # DSO symbols in a single left-to-right pass, so the DSO must appear
    # AFTER the static archive that needs it — attach it here (this target
    # precedes the OCCT archives on every consumer's link line).
    # (APPLE: OCCT links as Homebrew dylibs whose fontconfig/freetype deps
    # resolve via install names — no bare -l flags are wanted here.)
    target_link_libraries(libslic3r_from_source PUBLIC fontconfig freetype)
endif()

# Public headers such as ObjColorUtils.hpp expose OpenCV types to consumers.
target_include_directories(libslic3r_from_source SYSTEM PUBLIC ${OpenCV_INCLUDE_DIRS})
target_link_libraries(libslic3r_from_source PUBLIC ${OWZX_OPENCV_TARGETS})

message(STATUS "Linking OpenVDB ${OpenVDB_VERSION} for OpenVDBUtils")
target_link_libraries(libslic3r_from_source PUBLIC OpenVDB::openvdb)

if(TARGET openssl::openssl)
    target_link_libraries(libslic3r_cgal_from_source PRIVATE openssl::openssl)
    target_link_libraries(libslic3r_from_source PUBLIC openssl::openssl)
endif()

if(APPLE)
    find_library(FOUNDATION Foundation REQUIRED)
    find_library(MODELIO ModelIO REQUIRED)
    target_link_libraries(libslic3r_from_source PUBLIC ${FOUNDATION} ${MODELIO})
endif()

# ─── 9. Linker options (MSVC) ─────────────────────────────────────────────
if(MSVC)
    # Debug info for crash address resolution (PDB with symbols for all libslic3r code)
    target_compile_options(libslic3r_from_source PRIVATE /Zi)
    # Treat source files as UTF-8 regardless of system codepage. Upstream sources
    # (e.g. PrintConfig.cpp uses L(u8"...") with non-ASCII chars like the degree-C
    # symbol) are UTF-8 without BOM; without /utf-8 MSVC on a non-English locale
    # (e.g. codepage 936) misinterprets multibyte sequences and fails with C2001.
    target_compile_options(libslic3r_from_source PRIVATE /utf-8)
    # NO propagated /DEBUG here. An earlier /DEBUG in this PUBLIC list made
    # EVERY consumer (8+ test executables, owzx-cli) emit a ~1 GB full PDB at
    # link, ~8 GB per verify run — on the E: drive this repeatedly exhausted
    # disk and killed ninja mid-build. The main exe keeps its own
    # /Zi + /DEBUG:FULL (CMakeLists.txt), whose PDB still merges the /Zi
    # objects of libslic3r, so crash diagnosis is unaffected. Tests do not
    # need PDBs (QtTest assertions, no crash-dump symbolication).
    target_link_options(libslic3r_from_source PUBLIC
        /NODEFAULTLIB:LIBCMT
        /NODEFAULTLIB:libcpmt
        ${_delayload_libs}
    )
    # Only link delayimp.lib if there are delay-load targets
    if(_delayload_libs)
        target_link_libraries(libslic3r_from_source PUBLIC delayimp.lib)
    endif()
endif()

# ─── 10. Precompiled header support ──────────────────────────────────────────
# Use the upstream pchheader.hpp for PCH if enabled
option(LIBSLIC3R_PCH "Enable precompiled headers for libslic3r" ON)
if(LIBSLIC3R_PCH AND MSVC)
    # PCH header file exists in the source directory
    if(EXISTS "${LIBSLIC3R_SRC_DIR}/pchheader.hpp")
        target_precompile_headers(libslic3r_from_source PRIVATE
            "${LIBSLIC3R_SRC_DIR}/pchheader.hpp"
        )
        message(STATUS "libslic3r: Precompiled header enabled (pchheader.hpp)")
    endif()
endif()

# ─── 11. Create the INTERFACE libslic3r target ───────────────────────────────
# This is what the rest of the project links against.
# It provides the same interface as the pre-built import version.
add_library(libslic3r INTERFACE)

# Forward compile definitions
target_compile_definitions(libslic3r INTERFACE
    USE_TBB
    TBB_USE_CAPTURED_EXCEPTION=0
    NOMINMAX
    _USE_MATH_DEFINES
    BOOST_ALL_NO_LIB
    BOOST_USE_WINAPI_VERSION=0x602
    BOOST_SYSTEM_USE_UTF8
    HAS_CGAL
)

# Forward include directories
target_include_directories(libslic3r INTERFACE
    "${UPSTREAM_SRC}"
    "${LIBSLIC3R_GEN_DIR}"
)
# System includes are forwarded via libslic3r_from_source PUBLIC linkage.
# No need to duplicate them here — they propagate through target_link_libraries.

# Link to the compiled library
target_link_libraries(libslic3r INTERFACE libslic3r_from_source)

# Forward the linker options
if(MSVC)
    # Some installed TBB archives contain /GL objects. Start the Release
    # link in LTCG mode so link.exe need not restart with two live images.
    target_link_options(libslic3r INTERFACE
        "$<$<CONFIG:Release>:/LTCG>"
        /NODEFAULTLIB:LIBCMT
        /NODEFAULTLIB:libcpmt
        ${_delayload_libs}
    )
    if(_delayload_libs)
        target_link_libraries(libslic3r INTERFACE delayimp.lib)
    endif()
endif()

# Source group for IDE organization (only files under LIBSLIC3R_SRC_DIR)
set(_sg_files "")
foreach(_f ${ALL_LIBSLIC3R_SOURCES})
    string(FIND "${_f}" "${LIBSLIC3R_SRC_DIR}" _pos)
    if(_pos GREATER_EQUAL 0)
        list(APPEND _sg_files "${_f}")
    endif()
endforeach()
if(_sg_files)
    source_group(TREE "${LIBSLIC3R_SRC_DIR}" FILES ${_sg_files})
endif()

message(STATUS "=== libslic3r: Compiled from source ===")
message(STATUS "    Source dir: ${LIBSLIC3R_SRC_DIR}")
message(STATUS "    Generated headers: ${LIBSLIC3R_GEN_DIR}")

# ─── Compile concurrency cap for the engine ──────────────────────────────────
# libslic3r translation units (Eigen / CGAL / Boost heavy, PCH) take 2-3 GB of
# commit each. With the build at -j10 they exhausted system commit memory
# (cl C1060/C1076, Windows Resource-Exhaustion event 2004, and a GPU driver
# timeout on the same machine). Ninja job pool: at most OWZX_ENGINE_COMPILE_JOBS
# engine compiles at once; every other target keeps the full -j.
set(OWZX_ENGINE_COMPILE_JOBS 4 CACHE STRING "Max parallel libslic3r compiles (ninja job pool)")
set_property(GLOBAL APPEND PROPERTY JOB_POOLS owzx_engine_compile=${OWZX_ENGINE_COMPILE_JOBS})
set_target_properties(libslic3r_from_source libslic3r_cgal_from_source
    PROPERTIES JOB_POOL_COMPILE owzx_engine_compile)

