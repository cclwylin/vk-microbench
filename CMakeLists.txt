cmake_minimum_required(VERSION 3.16)
project(vk-microbench CXX)
set(CMAKE_CXX_STANDARD 17)
find_package(Vulkan REQUIRED)
add_executable(vk-microbench main.cpp)
target_link_libraries(vk-microbench Vulkan::Vulkan)

include(CTest)
if(BUILD_TESTING)
  add_executable(test-intervals tests/overlap_intervals.cpp)
  add_test(NAME overlap-intervals COMMAND test-intervals)
  option(VK_MICROBENCH_DEVICE_TESTS "Run functional tests on a Vulkan device" OFF)
  find_package(Python3 3.8 QUIET COMPONENTS Interpreter)
  if(Python3_Interpreter_FOUND)
    add_test(NAME capture-profiles COMMAND ${Python3_EXECUTABLE} -B
             ${CMAKE_CURRENT_SOURCE_DIR}/tests/profiles.py $<TARGET_FILE:vk-microbench>)
    add_test(NAME capture-index COMMAND ${Python3_EXECUTABLE} -B ${CMAKE_CURRENT_SOURCE_DIR}/tests/captures.py)
    add_test(NAME issue-cycles COMMAND ${Python3_EXECUTABLE} -B ${CMAKE_CURRENT_SOURCE_DIR}/tests/issue_cycles.py)
    add_test(NAME p5-cycles COMMAND ${Python3_EXECUTABLE} -B ${CMAKE_CURRENT_SOURCE_DIR}/tests/p5_cycles.py)
  endif()
  if(VK_MICROBENCH_DEVICE_TESTS)
    find_package(Python3 3.8 REQUIRED COMPONENTS Interpreter)
    add_test(NAME capture-headless COMMAND ${Python3_EXECUTABLE} -B
             ${CMAKE_CURRENT_SOURCE_DIR}/tests/headless.py $<TARGET_FILE:vk-microbench>)
    add_test(NAME capture-rendering COMMAND ${Python3_EXECUTABLE} -B
             ${CMAKE_CURRENT_SOURCE_DIR}/tests/rendering.py $<TARGET_FILE:vk-microbench>)
    add_test(NAME capture-smoke COMMAND ${Python3_EXECUTABLE} -B
             ${CMAKE_CURRENT_SOURCE_DIR}/tests/smoke.py $<TARGET_FILE:vk-microbench>)
    add_test(NAME overlap-readback COMMAND ${Python3_EXECUTABLE} -B
             ${CMAKE_CURRENT_SOURCE_DIR}/tests/overlap_readback.py $<TARGET_FILE:vk-microbench>)
    add_test(NAME simulator-p1-boundaries COMMAND ${Python3_EXECUTABLE} -B
             ${CMAKE_CURRENT_SOURCE_DIR}/tests/p1_boundaries.py $<TARGET_FILE:vk-microbench>)
    add_test(NAME simulator-baselines COMMAND ${Python3_EXECUTABLE}
             ${CMAKE_CURRENT_SOURCE_DIR}/tests/baselines.py $<TARGET_FILE:vk-microbench>)
    add_test(NAME simulator-p1 COMMAND ${Python3_EXECUTABLE}
             ${CMAKE_CURRENT_SOURCE_DIR}/tests/p1_cases.py $<TARGET_FILE:vk-microbench>)
    add_test(NAME simulator-p2 COMMAND ${Python3_EXECUTABLE}
             ${CMAKE_CURRENT_SOURCE_DIR}/tests/p2_cases.py $<TARGET_FILE:vk-microbench>)
    add_test(NAME simulator-p3 COMMAND ${Python3_EXECUTABLE}
             ${CMAKE_CURRENT_SOURCE_DIR}/tests/p3_cases.py $<TARGET_FILE:vk-microbench>)
    add_test(NAME simulator-p4 COMMAND ${Python3_EXECUTABLE}
             ${CMAKE_CURRENT_SOURCE_DIR}/tests/p4_cases.py $<TARGET_FILE:vk-microbench>)
    add_test(NAME simulator-p5 COMMAND ${Python3_EXECUTABLE}
             ${CMAKE_CURRENT_SOURCE_DIR}/tests/p5_cases.py $<TARGET_FILE:vk-microbench>)
    add_test(NAME simulator-p6 COMMAND ${Python3_EXECUTABLE}
             ${CMAKE_CURRENT_SOURCE_DIR}/tests/p6_cases.py $<TARGET_FILE:vk-microbench>)
  endif()
endif()
