cmake_minimum_required(VERSION 3.18)
if(NOT DEFINED ANDROID_STL)
  set(ANDROID_STL system)
endif()
project(dobby VERSION 0.3.0 LANGUAGES C CXX)

if(NOT ANDROID)
  message(FATAL_ERROR "dobby-android hanya mendukung Android")
endif()
if(DEFINED ANDROID_PLATFORM_LEVEL AND ANDROID_PLATFORM_LEVEL LESS 21)
  message(FATAL_ERROR "minSdk 21 diperlukan")
endif()

enable_language(ASM)
include(GNUInstallDirs)

option(DOBBY_DEBUG "Aktifkan logging debug" OFF)
option(DOBBY_BUILD_TESTS "Bangun tests" OFF)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)

set(DOBBY_SOURCES
  src/dobby.cc
  src/base/logging.cc
  src/platform/platform_posix.cc
  src/platform/ProcessRuntime.cc
  src/platform/xz_decoder.cc
  src/platform/code_patch.cc
  src/platform/clear_cache.c
  src/platform/android_compat.cc
  src/routing/inline_hook_routing.cc
  src/routing/instrument_routing.cc
  src/routing/instrument_routing_handler.cc
  src/resolver/symbol_resolver.cc
  src/plt/import_table.cc
  src/patch/patch.cc
)

if(ANDROID_ABI STREQUAL "arm64-v8a")
  list(APPEND DOBBY_SOURCES
    src/arch/arm64/InstructionRelocationARM64.cc
    src/arch/arm64/trampoline_arm64.cc
    src/arch/arm64/near_trampoline_arm64.cc
    src/arch/arm64/closure_bridge_arm64.cc
    src/arch/arm64/ClosureTrampolineARM64.cc
    src/arch/arm64/helper_arm64.cc
    src/arch/arm64/closure_bridge_arm64.S
    src/arch/arm64/closure_trampoline_arm64.S
  )
elseif(ANDROID_ABI STREQUAL "armeabi-v7a")
  list(APPEND DOBBY_SOURCES
    src/arch/arm/assembler-arm.cc
    src/arch/arm/codegen-arm.cc
    src/arch/arm/InstructionRelocationARM.cc
    src/arch/arm/trampoline_arm.cc
    src/arch/arm/closure_bridge_arm.cc
    src/arch/arm/ClosureTrampolineARM.cc
    src/arch/arm/helper_arm.cc
  )
elseif(ANDROID_ABI STREQUAL "x86_64")
  list(APPEND DOBBY_SOURCES
    src/arch/x64/assembler-x64.cc
    src/arch/x64/InstructionRelocationX64.cc
    src/arch/x64/trampoline_x64.cc
    src/arch/x64/closure_bridge_x64.cc
    src/arch/x64/ClosureTrampolineX64.cc
    src/arch/x64/helper_x64.cc
    src/arch/x64/closure_bridge_x64.S
    src/arch/x64/closure_trampoline_x64.S
    src/arch/x86/InstructionRelocationX86Shared.cc
    src/arch/x86/x86_insn_decode.c
  )
else()
  message(FATAL_ERROR "ANDROID_ABI tidak didukung: ${ANDROID_ABI}")
endif()

add_library(dobby SHARED ${DOBBY_SOURCES})
add_library(dobby_static STATIC ${DOBBY_SOURCES})
add_library(Dobby::dobby ALIAS dobby)
add_library(Dobby::dobby_static ALIAS dobby_static)
set_target_properties(dobby_static PROPERTIES OUTPUT_NAME dobby)

foreach(target dobby dobby_static)
  target_include_directories(${target}
    PUBLIC $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
           $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
    PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  target_compile_options(${target} PRIVATE
    -fvisibility=hidden
    -fPIC
    -fno-exceptions
    -fno-rtti
    -ffunction-sections
    -fdata-sections
    -Wall
    -Wno-unused-parameter
    -fstack-protector-strong
  )
  if(ANDROID_ABI STREQUAL "arm64-v8a")
    target_compile_options(${target} PRIVATE $<$<COMPILE_LANGUAGE:C,CXX>:-mbranch-protection=standard>)
  endif()
  if(ANDROID_ABI STREQUAL "armeabi-v7a")
    target_compile_options(${target} PRIVATE $<$<COMPILE_LANGUAGE:C,CXX>:-marm> $<$<COMPILE_LANGUAGE:C,CXX>:-fomit-frame-pointer>)
  endif()
  if(DOBBY_DEBUG)
    target_compile_definitions(${target} PRIVATE DOBBY_DEBUG)
  else()
    target_compile_definitions(${target} PRIVATE DOBBY_LOGGING_DISABLE)
  endif()
  target_link_libraries(${target} PUBLIC log dl)
endforeach()

target_link_options(dobby PRIVATE
  -Wl,-z,max-page-size=16384
  -Wl,-z,relro
  -Wl,-z,now
  -Wl,-z,noexecstack
  -Wl,--gc-sections
  -Wl,--exclude-libs,ALL
  -Wl,--version-script=${CMAKE_CURRENT_SOURCE_DIR}/cmake/dobby.version
)
set_target_properties(dobby PROPERTIES
  VERSION ${PROJECT_VERSION}
  SOVERSION ${PROJECT_VERSION_MAJOR})
if(ANDROID_ABI STREQUAL "arm64-v8a" OR ANDROID_ABI STREQUAL "x86_64")
  target_link_options(dobby PRIVATE -Wl,-z,common-page-size=16384)
endif()

if(DOBBY_BUILD_TESTS AND EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/tests/CMakeLists.txt)
  add_subdirectory(tests)
endif()

include(CMakePackageConfigHelpers)
install(TARGETS dobby dobby_static EXPORT DobbyTargets
  LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
  ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR})
install(DIRECTORY include/ DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
install(EXPORT DobbyTargets
  FILE DobbyTargets.cmake
  NAMESPACE Dobby::
  DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/Dobby)
configure_package_config_file(
  ${CMAKE_CURRENT_SOURCE_DIR}/cmake/DobbyConfig.cmake.in
  ${CMAKE_CURRENT_BINARY_DIR}/DobbyConfig.cmake
  INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/Dobby)
write_basic_package_version_file(
  ${CMAKE_CURRENT_BINARY_DIR}/DobbyConfigVersion.cmake
  VERSION ${PROJECT_VERSION}
  COMPATIBILITY SameMajorVersion)
install(FILES
  ${CMAKE_CURRENT_BINARY_DIR}/DobbyConfig.cmake
  ${CMAKE_CURRENT_BINARY_DIR}/DobbyConfigVersion.cmake
  DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/Dobby)
