cmake_minimum_required(VERSION 3.18)
if(NOT DEFINED ANDROID_STL)
  set(ANDROID_STL system)
endif()
project(dobby C CXX)

if(NOT ANDROID)
  message(FATAL_ERROR "dobby-android hanya mendukung Android")
endif()
if(DEFINED ANDROID_PLATFORM_LEVEL AND ANDROID_PLATFORM_LEVEL LESS 21)
  message(FATAL_ERROR "minSdk 21 diperlukan")
endif()

enable_language(ASM)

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
set_target_properties(dobby_static PROPERTIES OUTPUT_NAME dobby)

foreach(target dobby dobby_static)
  target_include_directories(${target} PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include
                                   PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
  target_compile_options(${target} PRIVATE
    -fvisibility=hidden
    -fPIC
    -fno-exceptions
    -fno-rtti
    -ffunction-sections
    -fdata-sections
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
  -Wl,--gc-sections
  -Wl,--exclude-libs,ALL
)
if(ANDROID_ABI STREQUAL "arm64-v8a" OR ANDROID_ABI STREQUAL "x86_64")
  target_link_options(dobby PRIVATE -Wl,-z,common-page-size=16384)
endif()

if(DOBBY_BUILD_TESTS AND EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/tests/CMakeLists.txt)
  add_subdirectory(tests)
endif()
