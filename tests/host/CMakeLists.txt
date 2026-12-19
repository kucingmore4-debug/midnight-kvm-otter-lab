cmake_minimum_required(VERSION 3.18)
project(dobby_host_tests C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)

get_filename_component(DOBBY_ROOT ${CMAKE_CURRENT_SOURCE_DIR}/../.. ABSOLUTE)

add_executable(host_tests
  main.cc
  ${DOBBY_ROOT}/src/arch/x86/x86_insn_decode.c
  ${DOBBY_ROOT}/src/platform/xz_decoder.cc)
target_include_directories(host_tests PRIVATE ${DOBBY_ROOT}/src ${DOBBY_ROOT}/include)
target_compile_options(host_tests PRIVATE -Wall -Wextra -g)
target_compile_definitions(host_tests PRIVATE DOBBY_LOGGING_DISABLE)
option(DOBBY_COVERAGE "Build host tests with coverage" OFF)
if(DOBBY_COVERAGE)
  target_compile_options(host_tests PRIVATE -fprofile-instr-generate -fcoverage-mapping)
  target_link_options(host_tests PRIVATE -fprofile-instr-generate)
endif()
if(CMAKE_BUILD_TYPE STREQUAL "Debug")
  target_compile_options(host_tests PRIVATE -fsanitize=address,undefined -fno-sanitize-recover=all)
  target_link_options(host_tests PRIVATE -fsanitize=address,undefined)
endif()
enable_testing()
add_test(NAME host_tests COMMAND host_tests)

add_executable(relocate_arm64
  ${DOBBY_ROOT}/tests/oracle/relocate_tool.cc
  ${DOBBY_ROOT}/tests/oracle/stubs.cc
  ${DOBBY_ROOT}/src/platform/android_compat.cc
  ${DOBBY_ROOT}/src/arch/arm64/InstructionRelocationARM64.cc)
target_compile_definitions(relocate_arm64 PRIVATE __aarch64__ DOBBY_LOGGING_DISABLE)
target_include_directories(relocate_arm64 PRIVATE ${DOBBY_ROOT}/src ${DOBBY_ROOT}/include)
target_link_libraries(relocate_arm64 PRIVATE pthread dl)

add_executable(relocate_arm
  ${DOBBY_ROOT}/tests/oracle/relocate_tool.cc
  ${DOBBY_ROOT}/tests/oracle/stubs.cc
  ${DOBBY_ROOT}/src/platform/android_compat.cc
  ${DOBBY_ROOT}/src/arch/arm/InstructionRelocationARM.cc
  ${DOBBY_ROOT}/src/arch/arm/assembler-arm.cc
  ${DOBBY_ROOT}/src/arch/arm/codegen-arm.cc)
target_compile_definitions(relocate_arm PRIVATE __arm__ DOBBY_LOGGING_DISABLE)
target_include_directories(relocate_arm PRIVATE ${DOBBY_ROOT}/src ${DOBBY_ROOT}/include)
target_link_libraries(relocate_arm PRIVATE pthread dl)

add_executable(relocate_x64
  ${DOBBY_ROOT}/tests/oracle/relocate_tool.cc
  ${DOBBY_ROOT}/tests/oracle/stubs.cc
  ${DOBBY_ROOT}/src/platform/android_compat.cc
  ${DOBBY_ROOT}/src/arch/x64/InstructionRelocationX64.cc
  ${DOBBY_ROOT}/src/arch/x86/InstructionRelocationX86Shared.cc
  ${DOBBY_ROOT}/src/arch/x86/x86_insn_decode.c)
target_compile_definitions(relocate_x64 PRIVATE DOBBY_LOGGING_DISABLE)
target_include_directories(relocate_x64 PRIVATE ${DOBBY_ROOT}/src ${DOBBY_ROOT}/include)
target_link_libraries(relocate_x64 PRIVATE pthread dl)
