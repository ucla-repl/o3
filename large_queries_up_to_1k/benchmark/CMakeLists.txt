cmake_minimum_required(VERSION 3.5)
project(large_query_benchmarks)

set(CMAKE_CXX_STANDARD 17)

# Headers and libduckdb locations. These are always supplied by compile.sh
# (-DDUCKDB_INCLUDE_DIR=... -DDUCKDB_LIB_DIR=...); no repo path is hardcoded here.
if(NOT DEFINED DUCKDB_INCLUDE_DIR OR NOT DEFINED DUCKDB_LIB_DIR)
    message(FATAL_ERROR
        "DUCKDB_INCLUDE_DIR and DUCKDB_LIB_DIR must be set. "
        "Build via benchmark/compile.sh <name> <duckdb-repo>/build/release "
        "instead of invoking cmake directly.")
endif()

include_directories(${DUCKDB_INCLUDE_DIR})
link_directories(${DUCKDB_LIB_DIR})

add_executable(run_benchmarks ${CMAKE_CURRENT_SOURCE_DIR}/run_benchmarks.cpp)
target_link_libraries(run_benchmarks duckdb)
target_compile_features(run_benchmarks PRIVATE cxx_std_17)

add_executable(profile_query ${CMAKE_CURRENT_SOURCE_DIR}/profile_query.cpp)
target_link_libraries(profile_query duckdb)
target_compile_features(profile_query PRIVATE cxx_std_17)
