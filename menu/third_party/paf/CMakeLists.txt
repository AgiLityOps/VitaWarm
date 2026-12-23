# ScePaf component for VitaSDK builds.
#
# The ScePaf headers and NID database in upstream VitaSDK are far too incomplete to drive the Quick
# Menu (no `Plugin::Find`, no `ui::Widget`, no `Text::SetString`, ...). We therefore build a private
# component from GrapheneCt's ScePaf reverse engineering project:
#
#   ScePaf-RE (pinned) --patch--> headers
#        |
#        +-- lib/*.emd --tools/emd2yml.py--> ScePaf.yml --vita-libs-gen--> libScePaf_stub_weak.a
#
# Everything is generated at build time; nothing but the patch and the converter script is vendored.

include_guard(GLOBAL)

set(SCEPAF_RE_TAG "b76d6ae00516b107d37e7e8a1a16211e3b729a07")
set(SCEPAF_RE_URL "https://github.com/GrapheneCt/ScePaf-RE/archive/${SCEPAF_RE_TAG}.tar.gz")
set(SCEPAF_RE_SHA256 "0e24499455e312634d52e9d19d239d443f3cb30c362e66cc3d29948b42761e15")

set(PAF_WORK_DIR "${CMAKE_BINARY_DIR}/_deps/paf" CACHE PATH "Working directory for the generated ScePaf component")
set(PAF_SOURCE_DIR "${PAF_WORK_DIR}/ScePaf-RE")
set(PAF_STUB_DIR "${PAF_WORK_DIR}/stubs")
set(PAF_YML "${PAF_WORK_DIR}/ScePaf.yml")
set(PAF_STUB_LIB "${PAF_STUB_DIR}/libScePaf_stub_weak.a")

# Optional override for offline builds (a copy of the pinned tarball).
set(PAF_SOURCE_ARCHIVE "" CACHE FILEPATH "Local ScePaf-RE tarball to use instead of downloading")

find_package(Python3 COMPONENTS Interpreter REQUIRED)

get_filename_component(VITASDK_BIN "$ENV{VITASDK}/bin" ABSOLUTE)
if(NOT EXISTS "${VITASDK_BIN}/vita-libs-gen")
  message(FATAL_ERROR "vita-libs-gen not found in ${VITASDK_BIN} -- is VITASDK set up?")
endif()

# ---------------------------------------------------------------------------
# 1. Fetch and patch ScePaf-RE once, at configure time.
# ---------------------------------------------------------------------------
if(NOT EXISTS "${PAF_SOURCE_DIR}/include/paf.h")
  find_program(PAF_PATCH_PROGRAM NAMES patch gpatch)
  if(NOT PAF_PATCH_PROGRAM)
    message(FATAL_ERROR "A `patch` program is required to adapt ScePaf-RE to VitaSDK")
  endif()

  if(PAF_SOURCE_ARCHIVE)
    set(PAF_ARCHIVE "${PAF_SOURCE_ARCHIVE}")
  else()
    set(PAF_ARCHIVE "${PAF_WORK_DIR}/ScePaf-RE-${SCEPAF_RE_TAG}.tar.gz")
    message(STATUS "Downloading ScePaf-RE ${SCEPAF_RE_TAG}")
    file(DOWNLOAD "${SCEPAF_RE_URL}" "${PAF_ARCHIVE}"
      EXPECTED_HASH "SHA256=${SCEPAF_RE_SHA256}"
      STATUS paf_download_status
      TLS_VERIFY ON)
    list(GET paf_download_status 0 paf_download_code)
    if(NOT paf_download_code EQUAL 0)
      list(GET paf_download_status 1 paf_download_message)
      message(FATAL_ERROR "Failed to download ScePaf-RE: ${paf_download_message}")
    endif()
  endif()

  file(MAKE_DIRECTORY "${PAF_WORK_DIR}/extract")
  file(ARCHIVE_EXTRACT INPUT "${PAF_ARCHIVE}" DESTINATION "${PAF_WORK_DIR}/extract")
  file(RENAME "${PAF_WORK_DIR}/extract/ScePaf-RE-${SCEPAF_RE_TAG}" "${PAF_SOURCE_DIR}")
  file(REMOVE_RECURSE "${PAF_WORK_DIR}/extract")

  message(STATUS "Patching ScePaf-RE headers for VitaSDK")
  execute_process(
    COMMAND "${PAF_PATCH_PROGRAM}" -p2 -s --forward -i
            "${CMAKE_CURRENT_SOURCE_DIR}/patches/scepaf-re-vitasdk.patch"
    WORKING_DIRECTORY "${PAF_SOURCE_DIR}"
    RESULT_VARIABLE paf_patch_result
    OUTPUT_QUIET)
  if(NOT paf_patch_result EQUAL 0)
    message(FATAL_ERROR "Failed to patch ScePaf-RE (patch returned ${paf_patch_result})")
  endif()
endif()

# ---------------------------------------------------------------------------
# 2. Generate the NID database and the import stubs.
# ---------------------------------------------------------------------------
add_custom_command(
  OUTPUT "${PAF_YML}"
  COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/emd2yml.py"
          "${PAF_SOURCE_DIR}/lib" "${PAF_YML}"
  COMMENT "Generating ScePaf NID database"
  DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/tools/emd2yml.py"
    "${PAF_SOURCE_DIR}/lib"
  VERBATIM
)

# vita-libs-gen writes a Makefile that drives the ARM assembler directly, so the VitaSDK bin
# directory has to be on PATH for this step.
if(CMAKE_HOST_WIN32)
  set(PAF_PATH_SEPARATOR "$<SEMICOLON>")
else()
  set(PAF_PATH_SEPARATOR ":")
endif()

add_custom_command(
  OUTPUT "${PAF_STUB_LIB}"
  COMMAND "${CMAKE_COMMAND}" -E rm -rf "${PAF_STUB_DIR}"
  COMMAND "${CMAKE_COMMAND}" -E make_directory "${PAF_STUB_DIR}"
  COMMAND "${VITASDK_BIN}/vita-libs-gen" "${PAF_YML}" "${PAF_STUB_DIR}"
  COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tools/archive_paf_stubs.py"
          "${PAF_STUB_DIR}" "${VITASDK_BIN}"
  COMMENT "Generating ScePaf import stubs"
  DEPENDS "${PAF_YML}"
  VERBATIM
)

add_custom_target(paf_stubs DEPENDS "${PAF_STUB_LIB}")

add_library(paf_stub STATIC IMPORTED GLOBAL)
add_dependencies(paf_stub paf_stubs)
set_target_properties(paf_stub PROPERTIES IMPORTED_LOCATION "${PAF_STUB_LIB}")

# ---------------------------------------------------------------------------
# 3. Usage target: link against `paf`.
# ---------------------------------------------------------------------------
add_library(paf INTERFACE)

target_include_directories(paf SYSTEM INTERFACE
  # Overrides first: they replace headers that need the official (non-VitaSDK) toolchain.
  "${CMAKE_CURRENT_SOURCE_DIR}/overrides"
  "${PAF_SOURCE_DIR}/include"
)

# The ScePaf headers live outside the SDK; expose the C++ standard library include directories so
# clang-tidy (which re-parses the compile commands with its own driver) can resolve them too.
# They are passed as compile options because CMake drops -isystem entries that the compiler adds
# implicitly (which is exactly what we need here: g++ adds them, clang-tidy's driver does not).
if(CMAKE_CXX_COMPILER_VERSION)
  foreach(paf_cxx_dir
          "$ENV{VITASDK}/arm-vita-eabi/include/c++/${CMAKE_CXX_COMPILER_VERSION}"
          "$ENV{VITASDK}/arm-vita-eabi/include/c++/${CMAKE_CXX_COMPILER_VERSION}/arm-vita-eabi")
    if(EXISTS "${paf_cxx_dir}")
      target_compile_options(paf INTERFACE $<$<COMPILE_LANGUAGE:CXX>:-isystem${paf_cxx_dir}>)
    endif()
  endforeach()
endif()

target_compile_options(paf INTERFACE
  # ScePaf is built with 16-bit wchar_t, and the headers rely on RTTI/exceptions being off.
  -fshort-wchar
  -fno-builtin
  $<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions>
  $<$<COMPILE_LANGUAGE:CXX>:-fno-rtti>
  "-D__declspec(x)="
  # paf/std/vector needs <limits> and paf/std/wchar.h needs <cstdarg>, which the pinned headers do
  # not pull in themselves (they relied on the official SDK's precompiled headers).
  # NOTE: a single `-include` entry -- CMake de-duplicates identical options in one target.
  $<$<COMPILE_LANGUAGE:CXX>:-include>
  $<$<COMPILE_LANGUAGE:CXX>:paf_prelude.h>
)

target_link_libraries(paf INTERFACE paf_stub)
