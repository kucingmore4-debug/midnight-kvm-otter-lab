cmake_minimum_required(VERSION 3.18)
project(dobby_linux_tests C CXX ASM)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)
option(DOBBY_SANITIZE_THREAD "Build Linux tests with ThreadSanitizer" OFF)
if(DOBBY_SANITIZE_THREAD)
  add_compile_options(-fsanitize=thread -g)
  add_link_options(-fsanitize=thread)
endif()
get_filename_component(DOBBY_ROOT ${CMAKE_CURRENT_SOURCE_DIR}/../.. ABSOLUTE)

set(DOBBY_SOURCES
  ${DOBBY_ROOT}/src/dobby.cc
  ${DOBBY_ROOT}/src/base/logging.cc
  ${DOBBY_ROOT}/src/platform/platform_posix.cc
  ${DOBBY_ROOT}/src/platform/ProcessRuntime.cc
  ${DOBBY_ROOT}/src/platform/xz_decoder.cc
  ${DOBBY_ROOT}/src/platform/code_patch.cc
  ${DOBBY_ROOT}/src/platform/clear_cache.c
  ${DOBBY_ROOT}/src/platform/android_compat.cc
  ${DOBBY_ROOT}/src/routing/inline_hook_routing.cc
  ${DOBBY_ROOT}/src/routing/instrument_routing.cc
  ${DOBBY_ROOT}/src/routing/instrument_routing_handler.cc
  ${DOBBY_ROOT}/src/resolver/symbol_resolver.cc
  ${DOBBY_ROOT}/src/plt/import_table.cc
  ${DOBBY_ROOT}/src/patch/patch.cc
  shim.cc)

if(CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64|arm64")
  list(APPEND DOBBY_SOURCES
    ${DOBBY_ROOT}/src/arch/arm64/InstructionRelocationARM64.cc
    ${DOBBY_ROOT}/src/arch/arm64/trampoline_arm64.cc
    ${DOBBY_ROOT}/src/arch/arm64/near_trampoline_arm64.cc
    ${DOBBY_ROOT}/src/arch/arm64/closure_bridge_arm64.cc
    ${DOBBY_ROOT}/src/arch/arm64/ClosureTrampolineARM64.cc
    ${DOBBY_ROOT}/src/arch/arm64/helper_arm64.cc
    ${DOBBY_ROOT}/src/arch/arm64/closure_bridge_arm64.S
    ${DOBBY_ROOT}/src/arch/arm64/closure_trampoline_arm64.S)
elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64")
  list(APPEND DOBBY_SOURCES
    ${DOBBY_ROOT}/src/arch/x64/assembler-x64.cc
    ${DOBBY_ROOT}/src/arch/x64/InstructionRelocationX64.cc
    ${DOBBY_ROOT}/src/arch/x64/trampoline_x64.cc
    ${DOBBY_ROOT}/src/arch/x64/closure_bridge_x64.cc
    ${DOBBY_ROOT}/src/arch/x64/ClosureTrampolineX64.cc
    ${DOBBY_ROOT}/src/arch/x64/helper_x64.cc
    ${DOBBY_ROOT}/src/arch/x64/closure_bridge_x64.S
    ${DOBBY_ROOT}/src/arch/x64/closure_trampoline_x64.S
    ${DOBBY_ROOT}/src/arch/x86/InstructionRelocationX86Shared.cc
    ${DOBBY_ROOT}/src/arch/x86/x86_insn_decode.c)
else()
  message(FATAL_ERROR "unsupported processor ${CMAKE_SYSTEM_PROCESSOR}")
endif()

add_library(dobby SHARED ${DOBBY_SOURCES})
if(CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64|arm64")
  include(CheckCXXCompilerFlag)
  check_cxx_compiler_flag("-mbranch-protection=standard" DOBBY_HAS_BRANCH_PROTECTION)
  if(DOBBY_HAS_BRANCH_PROTECTION)
    target_compile_options(dobby PRIVATE -mbranch-protection=standard)
  endif()
endif()
target_include_directories(dobby PUBLIC ${DOBBY_ROOT}/include PRIVATE ${DOBBY_ROOT}/src ${CMAKE_CURRENT_SOURCE_DIR}/shim)
target_compile_options(dobby PRIVATE -fvisibility=hidden -fPIC -fno-exceptions -fno-rtti -ffunction-sections -fdata-sections -Wall -Wno-unused-parameter)
target_compile_definitions(dobby PRIVATE DOBBY_LOGGING_DISABLE)
target_link_options(dobby PRIVATE -Wl,-z,relro -Wl,-z,now -Wl,-z,noexecstack -Wl,--gc-sections -Wl,--version-script=${DOBBY_ROOT}/cmake/dobby.version)
target_link_libraries(dobby PUBLIC dl pthread)

add_library(fixture_dep SHARED ${DOBBY_ROOT}/tests/fixture/fixture_dep.cc)
add_library(fixture_importer_a SHARED ${DOBBY_ROOT}/tests/fixture/fixture_importer.cc)
add_library(fixture_importer_b SHARED ${DOBBY_ROOT}/tests/fixture/fixture_importer.cc)
add_library(fixture SHARED ${DOBBY_ROOT}/tests/fixture/fixture.cc ${DOBBY_ROOT}/tests/fixture/fixture_asm.S)
target_compile_options(fixture PRIVATE -fno-optimize-sibling-calls)
target_compile_definitions(fixture_importer_a PRIVATE FIXTURE_CALL_NAME=fixture_call_dep_a)
target_compile_definitions(fixture_importer_b PRIVATE FIXTURE_CALL_NAME=fixture_call_dep_b)
target_link_libraries(fixture_importer_a PRIVATE fixture_dep)
target_link_libraries(fixture_importer_b PRIVATE fixture_dep)
target_include_directories(fixture PRIVATE ${DOBBY_ROOT}/tests/fixture)
target_link_options(fixture PRIVATE -Wl,-Bsymbolic)

add_executable(dobby_tests ${DOBBY_ROOT}/tests/native/main.cc)
target_include_directories(dobby_tests PRIVATE ${DOBBY_ROOT}/tests/fixture ${DOBBY_ROOT}/include)
target_link_libraries(dobby_tests PRIVATE dobby dl pthread m)
foreach(target fixture_dep fixture_importer_a fixture_importer_b fixture dobby_tests)
  target_compile_options(${target} PRIVATE -O2 -fno-omit-frame-pointer -Wall -Wextra)
  set_target_properties(${target} PROPERTIES BUILD_RPATH "$ORIGIN" INSTALL_RPATH "$ORIGIN")
endforeach()
add_custom_command(TARGET fixture POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E copy $<TARGET_FILE:fixture> ${CMAKE_CURRENT_BINARY_DIR}/libfixture_stripped.so
  COMMAND ${CMAKE_STRIP} ${CMAKE_CURRENT_BINARY_DIR}/libfixture_stripped.so)
