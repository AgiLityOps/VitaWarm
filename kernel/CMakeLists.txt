cmake_minimum_required(VERSION 3.16)

if(NOT DEFINED CMAKE_TOOLCHAIN_FILE)
  if(DEFINED ENV{VITASDK})
    set(CMAKE_TOOLCHAIN_FILE "$ENV{VITASDK}/share/vita.toolchain.cmake" CACHE PATH "toolchain file")
  else()
    message(FATAL_ERROR "Define VITASDK to point at the VitaSDK install.")
  endif()
endif()

project(VitaWarm C)
include("$ENV{VITASDK}/share/vita.cmake" REQUIRED)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

add_executable(VitaWarm src/vitawarm_v1_5_3.c)
target_compile_options(VitaWarm PRIVATE
  -O1 -Wall -Wextra -Werror -ffreestanding -fno-builtin -fno-stack-protector
  -fno-unwind-tables -fno-asynchronous-unwind-tables
  -mgeneral-regs-only
)
target_link_options(VitaWarm PRIVATE -nostdlib -nodefaultlibs)
target_link_libraries(VitaWarm
  SceSysmemForDriver_stub
  SceDisplayForDriver_stub
  SceThreadmgrForDriver_stub
  SceIofilemgrForDriver_stub
  SceSysrootForDriver_stub
  SceSysrootForKernel_stub
  taihenForKernel_stub
  taihenModuleUtils_stub
  gcc
)
set(VITA_MAKE_FSELF_FLAGS "")
set(VITA_ELF_CREATE_FLAGS "")
vita_create_self("VitaWarm-v1.5.3.skprx" VitaWarm
  UNSAFE
  CONFIG ${CMAKE_SOURCE_DIR}/exports.yml
)

vita_create_stubs(VitaWarmKernel_stubs VitaWarm ${CMAKE_SOURCE_DIR}/exports.yml KERNEL)

add_custom_command(
  OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/libVitaWarmKernel_stub.a
  COMMAND ${CMAKE_COMMAND} -E copy
    ${CMAKE_CURRENT_BINARY_DIR}/libVitaWarm_stub.a
    ${CMAKE_CURRENT_BINARY_DIR}/libVitaWarmKernel_stub.a
  DEPENDS libVitaWarm_stub.a
  COMMENT "Copying user stub to libVitaWarmKernel_stub.a"
)
add_custom_target(VitaWarmKernel_stub ALL
  DEPENDS ${CMAKE_CURRENT_BINARY_DIR}/libVitaWarmKernel_stub.a
)
