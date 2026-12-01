cmake_minimum_required(VERSION 3.10)
project(wheel_timer_test)

set(CMAKE_CXX_STANDARD 11)

include_directories(.)

IF (WIN32)
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -Wall -DNDEBUG -std=c++11 -O0 -g3 -ggdb -fPIC")
ELSE ()
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -Wall -DNDEBUG -std=c++11 -O2 -g3 -ggdb -fPIC")
ENDIF ()

add_executable(wheel_timer_test test.cpp)

# Fast correctness / edge-case tests. Does not run the million-timer benchmark.
add_executable(wheel_timer_edge_test tests/edge_test.cpp)
set_target_properties(wheel_timer_edge_test PROPERTIES COMPILE_FLAGS "-DWHEEL_TIMER_ENABLE_TEST_CLOCK")

# Existing unit checks from test.cpp, without the long benchmark.
add_executable(wheel_timer_unit_test test.cpp)
set_target_properties(wheel_timer_unit_test PROPERTIES COMPILE_FLAGS "-DWHEEL_TIMER_SKIP_BENCHMARK")

enable_testing()
add_test(NAME wheel_timer_edge_test COMMAND wheel_timer_edge_test)
add_test(NAME wheel_timer_unit_test COMMAND wheel_timer_unit_test)

# Comparison helper vs a min-heap timer. Not part of the default test suite.
add_executable(wheel_timer_bench_compare tests/bench_compare.cpp)
set_target_properties(wheel_timer_bench_compare PROPERTIES COMPILE_FLAGS "-DWHEEL_TIMER_ENABLE_TEST_CLOCK")
