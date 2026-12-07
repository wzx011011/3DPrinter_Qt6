# PatchStateCheck.cmake -- behavior regression for OrcaSlicer patch-state
# detection (cmake/ApplyOrcaSlicerPatches.cmake).
#
# Recomputes, independently of any configure run, (1) the patch-series
# fingerprint hash and (2) the SHA-256 of the submodule's tracked diff, then
# compares both against the stamp configure wrote into the build tree.
# A tampered stamp copy must be rejected, and representative post-patch
# markers must be present in the patched submodule tree. Run via CTest:
#   cmake -DOWZX_SRC=<repo> -DOWZX_BUILD=<build> -P tests/PatchStateCheck.cmake

if(NOT DEFINED OWZX_SRC OR NOT DEFINED OWZX_BUILD)
    message(FATAL_ERROR "PatchStateCheck requires -DOWZX_SRC and -DOWZX_BUILD")
endif()

set(PATCH_DIR "${OWZX_SRC}/patches/orcaslicer")
set(SUBMODULE_DIR "${OWZX_SRC}/third_party/OrcaSlicer")
set(STAMP_PATH "${OWZX_BUILD}/owzx-orcaslicer-patches.stamp")

find_program(OWZX_GIT_EXECUTABLE git)
if(NOT OWZX_GIT_EXECUTABLE)
    message(FATAL_ERROR "PatchStateCheck: git not found on PATH")
endif()

# Series fingerprint: per-file SHA-256 hex strings, each followed by ';',
# hashed again -- mirrors OWZX_SERIES_FINGERPRINT in the apply module.
file(GLOB OWZX_CHECK_PATCHES "${PATCH_DIR}/*.patch")
list(SORT OWZX_CHECK_PATCHES)
if(NOT OWZX_CHECK_PATCHES)
    message(FATAL_ERROR "PatchStateCheck: no patch files under ${PATCH_DIR}")
endif()
set(OWZX_CHECK_FINGERPRINT "")
foreach(patch_file IN LISTS OWZX_CHECK_PATCHES)
    file(SHA256 "${patch_file}" patch_file_hash)
    string(APPEND OWZX_CHECK_FINGERPRINT "${patch_file_hash};")
endforeach()
string(SHA256 OWZX_CHECK_SERIES_HASH "${OWZX_CHECK_FINGERPRINT}")

execute_process(
    COMMAND "${OWZX_GIT_EXECUTABLE}" diff --binary HEAD
    WORKING_DIRECTORY "${SUBMODULE_DIR}"
    OUTPUT_VARIABLE OWZX_CHECK_DIFF_OUTPUT
    RESULT_VARIABLE OWZX_CHECK_DIFF_RESULT
    ERROR_VARIABLE OWZX_CHECK_DIFF_ERROR)
if(NOT OWZX_CHECK_DIFF_RESULT EQUAL 0)
    message(FATAL_ERROR "PatchStateCheck: git diff failed: ${OWZX_CHECK_DIFF_ERROR}")
endif()
string(SHA256 OWZX_CHECK_DIFF_HASH "${OWZX_CHECK_DIFF_OUTPUT}")

function(owzx_check_stamp stamp_path out_var)
    set(ok TRUE)
    if(NOT EXISTS "${stamp_path}")
        set(ok FALSE)
    else()
        file(STRINGS "${stamp_path}" stamp_lines)
        list(LENGTH stamp_lines stamp_count)
        if(NOT stamp_count EQUAL 2)
            set(ok FALSE)
        else()
            list(GET stamp_lines 0 stamped_series)
            list(GET stamp_lines 1 stamped_diff)
            if(NOT stamped_series STREQUAL OWZX_CHECK_SERIES_HASH
               OR NOT stamped_diff STREQUAL OWZX_CHECK_DIFF_HASH)
                set(ok FALSE)
            endif()
        endif()
    endif()
    set(${out_var} ${ok} PARENT_SCOPE)
endfunction()

owzx_check_stamp("${STAMP_PATH}" STAMP_OK)
if(NOT STAMP_OK)
    message(FATAL_ERROR
        "PatchStateCheck: stamp ${STAMP_PATH} does not match the current patch "
        "series and submodule diff. The patched state is stale or the submodule "
        "tree was hand-edited; re-run cmake configure to re-apply the series.")
endif()

# Negative checks: tampered series hash and tampered diff hash must both be
# rejected by the same comparison, proving the detection actually detects.
set(TAMPER_DIR "${OWZX_BUILD}/PatchStateCheck-tamper")
file(MAKE_DIRECTORY "${TAMPER_DIR}")
file(WRITE "${TAMPER_DIR}/bad-series.stamp"
     "0000000000000000000000000000000000000000000000000000000000000000\n${OWZX_CHECK_DIFF_HASH}\n")
owzx_check_stamp("${TAMPER_DIR}/bad-series.stamp" TAMPER_SERIES_OK)
if(TAMPER_SERIES_OK)
    message(FATAL_ERROR "PatchStateCheck: tampered series hash was NOT rejected")
endif()
file(WRITE "${TAMPER_DIR}/bad-diff.stamp"
     "${OWZX_CHECK_SERIES_HASH}\n0000000000000000000000000000000000000000000000000000000000000000\n")
owzx_check_stamp("${TAMPER_DIR}/bad-diff.stamp" TAMPER_DIFF_OK)
file(REMOVE_RECURSE "${TAMPER_DIR}")
if(TAMPER_DIFF_OK)
    message(FATAL_ERROR "PatchStateCheck: tampered diff hash was NOT rejected")
endif()

# Content markers: representative hunks from the series must be present in
# the patched tree (0015 hull sharing, 0025 deferred hull + P3 fix).
foreach(marker_spec
        "src/libslic3r/Model.cpp|always drop the cached 3D hull"
        "src/libslic3r/Format/bbs_3mf.cpp|HULL-SHARE"
        "src/libslic3r/Model.hpp|m_deferred_convex_hull")
    string(REPLACE "|" ";" marker_parts "${marker_spec}")
    list(GET marker_parts 0 marker_file)
    list(GET marker_parts 1 marker_text)
    file(STRINGS "${SUBMODULE_DIR}/${marker_file}" marker_hits REGEX "${marker_text}")
    if(NOT marker_hits)
        message(FATAL_ERROR
            "PatchStateCheck: marker '${marker_text}' missing from ${marker_file}; "
            "the patch series is not applied to the submodule tree")
    endif()
endforeach()

message(STATUS "PatchStateCheck OK: series=${OWZX_CHECK_SERIES_HASH}")
