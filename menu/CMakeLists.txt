cmake_minimum_required(VERSION 3.16)

if(NOT DEFINED CMAKE_TOOLCHAIN_FILE)
  if(DEFINED ENV{VITASDK})
    set(CMAKE_TOOLCHAIN_FILE "$ENV{VITASDK}/share/vita.toolchain.cmake" CACHE PATH "VitaSDK toolchain")
  else()
    message(FATAL_ERROR "Set VITASDK before configuring this project")
  endif()
endif()

project(VitaWarmMenu VERSION 1.5.4 LANGUAGES C CXX ASM)

include("$ENV{VITASDK}/share/vita.cmake" REQUIRED)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 11)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_subdirectory(third_party/paf)

set(RESOURCE_RCO "${CMAKE_SOURCE_DIR}/resource/vitawarm.rco")
if(NOT EXISTS "${RESOURCE_RCO}")
  message(FATAL_ERROR "${RESOURCE_RCO} is missing. Run ./tools/build_rco.sh first.")
endif()

add_executable(${PROJECT_NAME}
  src/main.cpp
  src/vitawarm_impose.cpp
  src/vitawarm_log.cpp
  src/vitawarm_rco.S
)

target_include_directories(${PROJECT_NAME} PRIVATE
  ${CMAKE_SOURCE_DIR}/src
  ${CMAKE_SOURCE_DIR}/resource
)

target_compile_options(${PROJECT_NAME} PRIVATE
  -Wall
  -Wextra
  $<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions>
  $<$<COMPILE_LANGUAGE:CXX>:-fno-rtti>
  $<$<COMPILE_LANGUAGE:ASM>:-I${CMAKE_SOURCE_DIR}/resource>
)

target_link_options(${PROJECT_NAME} PRIVATE
  -Wl,-e,module_start
  -Wl,-q
  -nostdlib
)

target_link_libraries(${PROJECT_NAME} PRIVATE
  gcc
  SceIofilemgr_stub
  SceLibKernel_stub
  SceKernelThreadMgr_stub
  taihen_stub
  paf
  ${CMAKE_SOURCE_DIR}/lib/libVitaWarmKernel_stub.a
)

# VitaWarmKernel is a kernel syscall library. Allow this user SUPRX to import it.
set(VITA_ELF_CREATE_FLAGS "-p")

add_dependencies(${PROJECT_NAME} paf_stubs)

vita_create_self(VitaWarmMenu-v1.5.4.suprx
  ${PROJECT_NAME}
  CONFIG "${CMAKE_SOURCE_DIR}/vitawarm_menu.yml"
  UNSAFE
)
