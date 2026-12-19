add_library(fixture_dep SHARED fixture/fixture_dep.cc)
add_library(fixture_importer_a SHARED fixture/fixture_importer.cc)
add_library(fixture_importer_b SHARED fixture/fixture_importer.cc)
add_library(fixture SHARED fixture/fixture.cc fixture/fixture_asm.S)
add_executable(dobby_tests native/main.cc)
add_executable(dobby_corpus corpus/main.cc)
add_library(tierb SHARED tier_b/native.cc)
add_library(firebase_runner SHARED firebase/native_runner.cc native/main.cc)

target_compile_options(fixture PRIVATE -fno-optimize-sibling-calls)
target_compile_definitions(fixture_importer_a PRIVATE FIXTURE_CALL_NAME=fixture_call_dep_a)
target_compile_definitions(fixture_importer_b PRIVATE FIXTURE_CALL_NAME=fixture_call_dep_b)
target_link_libraries(fixture_importer_a PRIVATE fixture_dep)
target_link_libraries(fixture_importer_b PRIVATE fixture_dep)
target_include_directories(fixture PRIVATE fixture)
target_link_options(fixture PRIVATE -Wl,-Bsymbolic)
target_include_directories(dobby_tests PRIVATE fixture ${CMAKE_SOURCE_DIR}/include)
target_link_libraries(dobby_tests PRIVATE dobby dl)
target_include_directories(dobby_corpus PRIVATE ${CMAKE_SOURCE_DIR}/include)
target_link_libraries(dobby_corpus PRIVATE dobby dl)
target_include_directories(tierb PRIVATE ${CMAKE_SOURCE_DIR}/include)
target_link_libraries(tierb PRIVATE dobby log)
target_compile_definitions(firebase_runner PRIVATE DOBBY_TEST_LIBRARY)
target_include_directories(firebase_runner PRIVATE fixture ${CMAKE_SOURCE_DIR}/include)
target_link_libraries(firebase_runner PRIVATE dobby dl log)

foreach(target fixture_dep fixture_importer_a fixture_importer_b fixture dobby_tests dobby_corpus tierb firebase_runner)
  target_compile_options(${target} PRIVATE -O2 -fno-omit-frame-pointer -Wall -Wextra)
  set_target_properties(${target} PROPERTIES
    BUILD_RPATH "$ORIGIN"
    INSTALL_RPATH "$ORIGIN")
endforeach()

add_custom_command(TARGET fixture POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E copy $<TARGET_FILE:fixture> ${CMAKE_CURRENT_BINARY_DIR}/libfixture_stripped.so
  COMMAND ${CMAKE_STRIP} ${CMAKE_CURRENT_BINARY_DIR}/libfixture_stripped.so)
