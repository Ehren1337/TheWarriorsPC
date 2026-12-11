# Small source-independent checks for the root libraries.
add_executable(temp_uniform_record_test "${PROJECT_SOURCE_DIR}/tests/uniform_record.c")
target_include_directories(temp_uniform_record_test PRIVATE "${PROJECT_SOURCE_DIR}/src/render")
target_compile_features(temp_uniform_record_test PRIVATE c_std_11)
add_test(NAME temp-uniform-record COMMAND temp_uniform_record_test)

add_executable(temp_symbols_test "${PROJECT_SOURCE_DIR}/tests/symbols.cpp")
target_compile_features(temp_symbols_test PRIVATE cxx_std_17)
target_link_libraries(temp_symbols_test PRIVATE temp_recomp_profiling)
add_test(NAME temp-symbols COMMAND temp_symbols_test)
set_tests_properties(temp-uniform-record temp-symbols PROPERTIES TIMEOUT 60)
