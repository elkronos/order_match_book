cmake_minimum_required(VERSION 3.20)
project(orderbook LANGUAGES CXX)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  set(OB_TOP_LEVEL ON)
else()
  set(OB_TOP_LEVEL OFF)
endif()

option(OB_BUILD_DEV "Build the CLI, benchmark and tests" ${OB_TOP_LEVEL})
option(OB_NATIVE "Tune the CLI, benchmark and tests for the build machine (-march=native)" ON)
option(OB_SANITIZE "Build them with AddressSanitizer + UndefinedBehaviorSanitizer" OFF)

# The library itself. Consumers get the include path and the C++20 requirement,
# never our warning, tuning or sanitizer flags.
add_library(orderbook INTERFACE)
add_library(orderbook::orderbook ALIAS orderbook)
target_include_directories(orderbook INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_compile_features(orderbook INTERFACE cxx_std_20)

if(NOT OB_BUILD_DEV)
  return()
endif()

set(CMAKE_CXX_EXTENSIONS OFF)
if(OB_TOP_LEVEL AND NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

add_library(ob_dev INTERFACE)
target_link_libraries(ob_dev INTERFACE orderbook)
target_compile_options(ob_dev INTERFACE -Wall -Wextra -Wpedantic -Wshadow)
if(OB_SANITIZE)
  target_compile_options(ob_dev INTERFACE -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer)
  target_link_options(ob_dev INTERFACE -fsanitize=address,undefined)
elseif(OB_NATIVE)
  target_compile_options(ob_dev INTERFACE -march=native)
endif()

add_executable(ob_cli src/ob_cli.cpp)
target_link_libraries(ob_cli PRIVATE ob_dev)

add_executable(ob_bench bench/bench.cpp)
target_link_libraries(ob_bench PRIVATE ob_dev)

add_executable(ob_unit_tests tests/unit_tests.cpp)
target_link_libraries(ob_unit_tests PRIVATE ob_dev)

add_executable(ob_differential_test tests/differential_test.cpp)
target_link_libraries(ob_differential_test PRIVATE ob_dev)

enable_testing()
add_test(NAME unit COMMAND ob_unit_tests)
add_test(NAME differential COMMAND ob_differential_test 300 4000)
